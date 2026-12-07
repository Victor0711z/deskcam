// =============================================================
// rk/mpp_decoder.cpp — RK3588 MPP 硬件 MJPEG 解码（纯 V2 DMA-BUF 零拷贝版）
// =============================================================

#include "mpp_decoder.h"

extern "C" {
#include <rockchip/rk_mpi.h>
}

#include <cstdio>
#include <cstring>

namespace {

int align16(int v) {
    return (v + 15) & ~15;
}

const char* mpp_fmt_name(MppFrameFormat fmt) {
    switch (fmt & MPP_FRAME_FMT_MASK) {
        case MPP_FMT_YUV420SP:    return "NV12 (YUV420SP)";
        case MPP_FMT_YUV420SP_VU: return "NV21 (YUV420SP_VU)";
        case MPP_FMT_YUV422SP:    return "NV16 (YUV422SP)";
        default:                  return "OTHER";
    }
}

}  // namespace

MppDecoder::~MppDecoder() {
    close();
}

bool MppDecoder::init(int width, int height) {
    close();
    width_  = width;
    height_ = height;

    // 1. 创建并初始化 MPP MJPEG 硬件解码器
    MPP_RET ret = mpp_create(&ctx_, &mpi_);
    if (ret != MPP_OK) {
        printf("[MppDecoder] mpp_create 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    ret = mpp_init(ctx_, MPP_CTX_DEC, MPP_VIDEO_CodingMJPEG);
    if (ret != MPP_OK) {
        printf("[MppDecoder] mpp_init(MJPEG) 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    // 2. 硬件直接输出 NV12（即使是 C270 的 4:2:2 JPEG 也由硬件直接转成 NV12）
    MppFrameFormat out_fmt = MPP_FMT_YUV420SP;
    mpi_->control(ctx_, MPP_DEC_SET_OUTPUT_FORMAT, &out_fmt);

    // 3. 创建 DRM/DMA-BUF 缓冲池
    ret = mpp_buffer_group_get_internal(&buf_grp_, MPP_BUFFER_TYPE_DRM);
    if (ret != MPP_OK) {
        printf("[MppDecoder] mpp_buffer_group_get_internal 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    pkt_buf_size_ = 512 * 1024;
    ret = mpp_buffer_get(buf_grp_, &pkt_buf_, pkt_buf_size_);
    if (ret != MPP_OK) {
        printf("[MppDecoder] 申请输入 JPEG 缓冲失败（ret=%d）\n", ret);
        close();
        return false;
    }

    frm_buf_size_ = static_cast<size_t>(align16(width_)) * align16(height_) * 2;

    printf("[MppDecoder] RK3588 MPP MJPEG 硬解初始化成功（%dx%d, V2 DMA-BUF 零拷贝模式）\n",
           width_, height_);
    return true;
}

std::optional<Frame> MppDecoder::decode(const Frame& mjpeg) {
    if (!ctx_ || !mpi_ || !buf_grp_ || !mjpeg.vaddr || mjpeg.size == 0) {
        return std::nullopt;
    }

    if (mjpeg.size > pkt_buf_size_) {
        if (pkt_buf_) {
            mpp_buffer_put(pkt_buf_);
            pkt_buf_ = nullptr;
        }
        pkt_buf_size_ = mjpeg.size + 65536;
        if (mpp_buffer_get(buf_grp_, &pkt_buf_, pkt_buf_size_) != MPP_OK) {
            return std::nullopt;
        }
    }

    // 1. 准备输入 JPEG 包（约 80~120 KB，UVC 采集本就在 CPU 内存）
    std::memcpy(mpp_buffer_get_ptr(pkt_buf_), mjpeg.vaddr, mjpeg.size);
    MppPacket packet = nullptr;
    if (mpp_packet_init_with_buffer(&packet, pkt_buf_) != MPP_OK) {
        return std::nullopt;
    }
    mpp_packet_set_length(packet, mjpeg.size);
    mpp_packet_set_pts(packet, mjpeg.ts_us);

    // 2. 从解码缓冲池取一块硬件显存 frm_buf，交给硬件直接往里写 NV12 像素
    MppBuffer frm_buf = nullptr;
    if (mpp_buffer_get(buf_grp_, &frm_buf, frm_buf_size_) != MPP_OK) {
        mpp_packet_deinit(&packet);
        return std::nullopt;
    }

    MppFrame mpp_frame = nullptr;
    if (mpp_frame_init(&mpp_frame) != MPP_OK) {
        mpp_buffer_put(frm_buf);
        mpp_packet_deinit(&packet);
        return std::nullopt;
    }
    mpp_frame_set_buffer(mpp_frame, frm_buf);

    // 3. 提交硬件解码任务（INPUT 端口）
    MppTask task = nullptr;
    MPP_RET ret = mpi_->poll(ctx_, MPP_PORT_INPUT, MPP_POLL_BLOCK);
    if (ret == MPP_OK) ret = mpi_->dequeue(ctx_, MPP_PORT_INPUT, &task);
    if (ret != MPP_OK || !task) {
        mpp_frame_deinit(&mpp_frame);
        mpp_buffer_put(frm_buf);
        mpp_packet_deinit(&packet);
        return std::nullopt;
    }

    mpp_task_meta_set_packet(task, KEY_INPUT_PACKET, packet);
    mpp_task_meta_set_frame(task, KEY_OUTPUT_FRAME, mpp_frame);
    ret = mpi_->enqueue(ctx_, MPP_PORT_INPUT, task);
    if (ret != MPP_OK) {
        mpp_frame_deinit(&mpp_frame);
        mpp_buffer_put(frm_buf);
        mpp_packet_deinit(&packet);
        return std::nullopt;
    }

    // 4. 等待硬件解码完成并取回结果（OUTPUT 端口）
    MppFrame out_frame = nullptr;
    ret = mpi_->poll(ctx_, MPP_PORT_OUTPUT, MPP_POLL_BLOCK);
    if (ret == MPP_OK) ret = mpi_->dequeue(ctx_, MPP_PORT_OUTPUT, &task);
    if (ret == MPP_OK && task) {
        mpp_task_meta_get_frame(task, KEY_OUTPUT_FRAME, &out_frame);
        mpi_->enqueue(ctx_, MPP_PORT_OUTPUT, task);
    }

    mpp_packet_deinit(&packet);

    if (!out_frame || mpp_frame_get_errinfo(out_frame)) {
        if (out_frame) mpp_frame_deinit(&out_frame);
        mpp_buffer_put(frm_buf);
        return std::nullopt;
    }

    const int w          = static_cast<int>(mpp_frame_get_width(out_frame));
    const int h          = static_cast<int>(mpp_frame_get_height(out_frame));
    const int hor_stride = static_cast<int>(mpp_frame_get_hor_stride(out_frame));
    const int ver_stride = static_cast<int>(mpp_frame_get_ver_stride(out_frame));
    const MppFrameFormat fmt = mpp_frame_get_fmt(out_frame);

    // 释放 MppFrame 壳子，但保留底层硬件显存 frm_buf 给下游编码器直接读！
    mpp_frame_deinit(&out_frame);

    // ==================== V2 零拷贝核心代码（输出侧）====================
    // 不做任何 memcpy！直接取出这张画面的“取货单编号” dma_fd，
    // 并把释放函数 mpp_buffer_put 托付给 Frame::holder：
    //   下游编码器用完这帧、Frame 自动销毁时，holder 会自动把显存还回解码池。
    // ==================================================================
    const int dma_fd = mpp_buffer_get_fd(frm_buf);
    if (!logged_info_) {
        printf("[MppDecoder] 首帧硬解成功（零拷贝导出）：%dx%d（stride=%dx%d, 格式=%s, dma_fd=%d）\n",
               w, h, hor_stride, ver_stride, mpp_fmt_name(fmt), dma_fd);
        logged_info_ = true;
    }

    Frame out;
    out.frame_id   = mjpeg.frame_id;
    out.ts_us      = mjpeg.ts_us;
    out.width      = w;
    out.height     = h;
    out.hor_stride = hor_stride;
    out.ver_stride = ver_stride;
    out.fmt        = PixelFormat::NV12;
    out.dma_fd     = dma_fd;
    out.vaddr      = nullptr;  // 零拷贝路径下 CPU 不碰像素地址
    out.size       = mpp_buffer_get_size(frm_buf);
    out.buf_index  = -1;
    out.holder     = std::shared_ptr<void>(frm_buf, [](void* p) {
        mpp_buffer_put(p);
    });
    return out;
}

void MppDecoder::close() {
    if (pkt_buf_) {
        mpp_buffer_put(pkt_buf_);
        pkt_buf_ = nullptr;
    }
    if (ctx_) {
        mpp_destroy(ctx_);
        ctx_ = nullptr;
        mpi_ = nullptr;
    }
    if (buf_grp_) {
        mpp_buffer_group_put(buf_grp_);
        buf_grp_ = nullptr;
    }
    pkt_buf_size_ = 0;
    frm_buf_size_ = 0;
    width_        = 0;
    height_       = 0;
    logged_info_  = false;
}
