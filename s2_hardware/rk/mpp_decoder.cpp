// =============================================================
// rk/mpp_decoder.cpp — RK3588 MPP 硬件 MJPEG 解码模块实现（Task API）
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
        case MPP_FMT_YUV420P:     return "I420 (YUV420P)";
        case MPP_FMT_YUV422P:     return "I422 (YUV422P)";
        default:                  return "OTHER";
    }
}

void copy_nv12_strided(const uint8_t* src, uint8_t* dst,
                       int w, int h, int hor_stride, int ver_stride) {
    if (hor_stride == w && ver_stride == h) {
        std::memcpy(dst, src, static_cast<size_t>(w) * h * 3 / 2);
        return;
    }
    for (int y = 0; y < h; y++) {
        std::memcpy(dst + static_cast<size_t>(y) * w,
                    src + static_cast<size_t>(y) * hor_stride,
                    static_cast<size_t>(w));
    }
    const uint8_t* src_uv = src + static_cast<size_t>(hor_stride) * ver_stride;
    uint8_t*       dst_uv = dst + static_cast<size_t>(w) * h;
    for (int y = 0; y < h / 2; y++) {
        std::memcpy(dst_uv + static_cast<size_t>(y) * w,
                    src_uv + static_cast<size_t>(y) * hor_stride,
                    static_cast<size_t>(w));
    }
}

void copy_nv16_to_nv12(const uint8_t* src, uint8_t* dst,
                       int w, int h, int hor_stride, int ver_stride) {
    for (int y = 0; y < h; y++) {
        std::memcpy(dst + static_cast<size_t>(y) * w,
                    src + static_cast<size_t>(y) * hor_stride,
                    static_cast<size_t>(w));
    }
    const uint8_t* src_uv = src + static_cast<size_t>(hor_stride) * ver_stride;
    uint8_t*       dst_uv = dst + static_cast<size_t>(w) * h;
    for (int y = 0; y < h / 2; y++) {
        const uint8_t* row0 = src_uv + static_cast<size_t>(2 * y) * hor_stride;
        const uint8_t* row1 = row0 + hor_stride;
        uint8_t*       out  = dst_uv + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; x++) {
            out[x] = static_cast<uint8_t>((static_cast<int>(row0[x]) + static_cast<int>(row1[x]) + 1) >> 1);
        }
    }
}

}  // namespace

MppDecoder::MppDecoder(bool zero_copy) : zero_copy_(zero_copy) {}

MppDecoder::~MppDecoder() {
    close();
}

bool MppDecoder::init(int width, int height) {
    close();
    width_  = width;
    height_ = height;

    // 1. 创建 MPP 解码上下文并初始化为 MJPEG 硬件解码器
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

    // 2. 指示 MPP 硬件解码器直接输出 NV12（即使是 4:2:2 JPEG 也直接硬件转 NV12）
    MppFrameFormat out_fmt = MPP_FMT_YUV420SP;
    ret = mpi_->control(ctx_, MPP_DEC_SET_OUTPUT_FORMAT, &out_fmt);
    if (ret != MPP_OK) {
        printf("[MppDecoder] 提示：MPP_DEC_SET_OUTPUT_FORMAT(NV12) 返回 %d\n", ret);
    }

    // 3. 创建 DRM/DMA-BUF 缓冲池（供输入 JPEG 包与输出解码帧使用）
    ret = mpp_buffer_group_get_internal(&buf_grp_, MPP_BUFFER_TYPE_DRM);
    if (ret != MPP_OK) {
        printf("[MppDecoder] mpp_buffer_group_get_internal 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    // 输入 JPEG 缓冲区预分配 512 KB（720p MJPEG 通常 40~150 KB）
    pkt_buf_size_ = 512 * 1024;
    ret = mpp_buffer_get(buf_grp_, &pkt_buf_, pkt_buf_size_);
    if (ret != MPP_OK) {
        printf("[MppDecoder] 申请输入 JPEG 缓冲失败（ret=%d）\n", ret);
        close();
        return false;
    }

    // 输出解码帧缓冲：按 16 字节对齐并预留 2 倍空间（兼容 NV12/NV16 与硬件对齐余量）
    frm_buf_size_ = static_cast<size_t>(align16(width_)) * align16(height_) * 2;

    if (!zero_copy_) {
        nv12_buf_.resize(static_cast<size_t>(width_) * height_ * 3 / 2);
    }

    printf("[MppDecoder] RK3588 MPP MJPEG 硬解初始化成功（%dx%d, Task API, 模式=%s）\n",
           width_, height_, zero_copy_ ? "DMA-BUF 零拷贝" : "普通内存拷贝(V1)");
    return true;
}

std::optional<Frame> MppDecoder::decode(const Frame& mjpeg) {
    if (!ctx_ || !mpi_ || !buf_grp_ || !mjpeg.vaddr || mjpeg.size == 0) {
        return std::nullopt;
    }

    // 若遇到超大 JPEG 帧，自动扩容输入缓冲
    if (mjpeg.size > pkt_buf_size_) {
        if (pkt_buf_) {
            mpp_buffer_put(pkt_buf_);
            pkt_buf_ = nullptr;
        }
        pkt_buf_size_ = mjpeg.size + 65536;
        if (mpp_buffer_get(buf_grp_, &pkt_buf_, pkt_buf_size_) != MPP_OK) {
            printf("[MppDecoder] 扩容输入 JPEG 缓冲失败\n");
            return std::nullopt;
        }
    }

    // 1. 把 V4L2 采回的 MJPEG 字节写入输入 DMA 缓冲并包装成 MppPacket
    std::memcpy(mpp_buffer_get_ptr(pkt_buf_), mjpeg.vaddr, mjpeg.size);
    MppPacket packet = nullptr;
    if (mpp_packet_init_with_buffer(&packet, pkt_buf_) != MPP_OK) {
        return std::nullopt;
    }
    mpp_packet_set_length(packet, mjpeg.size);
    mpp_packet_set_pts(packet, mjpeg.ts_us);

    // 2. 申请一块输出 DMA 缓冲并绑定到 MppFrame，交给硬件把解码像素写进去
    MppBuffer frm_buf = nullptr;
    if (mpp_buffer_get(buf_grp_, &frm_buf, frm_buf_size_) != MPP_OK) {
        printf("[MppDecoder] 申请输出解码缓冲失败\n");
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

    // 3. 提交硬件解码任务（INPUT 端口：poll → dequeue → 填输入/输出 → enqueue）
    MppTask task = nullptr;
    MPP_RET ret = mpi_->poll(ctx_, MPP_PORT_INPUT, MPP_POLL_BLOCK);
    if (ret != MPP_OK) {
        printf("[MppDecoder] poll(INPUT) 失败（ret=%d）\n", ret);
        mpp_frame_deinit(&mpp_frame);
        mpp_buffer_put(frm_buf);
        mpp_packet_deinit(&packet);
        return std::nullopt;
    }
    ret = mpi_->dequeue(ctx_, MPP_PORT_INPUT, &task);
    if (ret != MPP_OK || !task) {
        printf("[MppDecoder] dequeue(INPUT) 失败（ret=%d）\n", ret);
        mpp_frame_deinit(&mpp_frame);
        mpp_buffer_put(frm_buf);
        mpp_packet_deinit(&packet);
        return std::nullopt;
    }

    mpp_task_meta_set_packet(task, KEY_INPUT_PACKET, packet);
    mpp_task_meta_set_frame(task, KEY_OUTPUT_FRAME, mpp_frame);

    ret = mpi_->enqueue(ctx_, MPP_PORT_INPUT, task);
    if (ret != MPP_OK) {
        printf("[MppDecoder] enqueue(INPUT) 失败（ret=%d）\n", ret);
        mpp_frame_deinit(&mpp_frame);
        mpp_buffer_put(frm_buf);
        mpp_packet_deinit(&packet);
        return std::nullopt;
    }

    // 4. 等待硬件解码完成并取回结果（OUTPUT 端口：poll → dequeue → 取帧 → enqueue 归还任务槽）
    MppFrame out_frame = nullptr;
    ret = mpi_->poll(ctx_, MPP_PORT_OUTPUT, MPP_POLL_BLOCK);
    if (ret == MPP_OK) {
        ret = mpi_->dequeue(ctx_, MPP_PORT_OUTPUT, &task);
    }
    if (ret == MPP_OK && task) {
        mpp_task_meta_get_frame(task, KEY_OUTPUT_FRAME, &out_frame);
        mpi_->enqueue(ctx_, MPP_PORT_OUTPUT, task);
    }

    mpp_packet_deinit(&packet);

    if (!out_frame || mpp_frame_get_errinfo(out_frame)) {
        printf("[MppDecoder] 硬件解码该帧失败或有错\n");
        if (out_frame) mpp_frame_deinit(&out_frame);
        mpp_buffer_put(frm_buf);
        return std::nullopt;
    }

    const int w          = static_cast<int>(mpp_frame_get_width(out_frame));
    const int h          = static_cast<int>(mpp_frame_get_height(out_frame));
    const int hor_stride = static_cast<int>(mpp_frame_get_hor_stride(out_frame));
    const int ver_stride = static_cast<int>(mpp_frame_get_ver_stride(out_frame));
    const MppFrameFormat fmt = mpp_frame_get_fmt(out_frame);

    if (!logged_info_) {
        printf("[MppDecoder] 首帧硬解成功：%dx%d（stride=%dx%d, 格式=%s, dma_fd=%d）\n",
               w, h, hor_stride, ver_stride, mpp_fmt_name(fmt), mpp_buffer_get_fd(frm_buf));
        logged_info_ = true;
    }

    Frame out;
    out.frame_id  = mjpeg.frame_id;
    out.ts_us     = mjpeg.ts_us;
    out.width     = w;
    out.height    = h;
    out.fmt       = PixelFormat::NV12;
    out.buf_index = -1;

    if (!zero_copy_) {
        // ===== V1 模式：把硬件解码结果拷到普通 CPU 内存，再立即归还硬件缓冲 =====
        const uint8_t* src = static_cast<const uint8_t*>(mpp_buffer_get_ptr(frm_buf));
        const size_t nv12_size = static_cast<size_t>(w) * h * 3 / 2;
        if (nv12_buf_.size() != nv12_size) {
            nv12_buf_.resize(nv12_size);
        }

        const MppFrameFormat base_fmt = static_cast<MppFrameFormat>(fmt & MPP_FRAME_FMT_MASK);
        if (base_fmt == MPP_FMT_YUV420SP) {
            copy_nv12_strided(src, nv12_buf_.data(), w, h, hor_stride, ver_stride);
        } else if (base_fmt == MPP_FMT_YUV422SP) {
            copy_nv16_to_nv12(src, nv12_buf_.data(), w, h, hor_stride, ver_stride);
        } else {
            printf("[MppDecoder] 暂不支持的硬件输出格式：%s（0x%x）\n", mpp_fmt_name(fmt), fmt);
            mpp_frame_deinit(&out_frame);
            mpp_buffer_put(frm_buf);
            return std::nullopt;
        }

        mpp_frame_deinit(&out_frame);
        mpp_buffer_put(frm_buf);

        out.hor_stride = w;
        out.ver_stride = h;
        out.dma_fd     = -1;
        out.vaddr      = nv12_buf_.data();
        out.size       = nv12_size;
    } else {
        // ===== V2 零拷贝模式（Step 2 启用）：直接导出 DMA-BUF fd，并用 holder 托管归还 =====
        mpp_frame_deinit(&out_frame);  // 释放 MppFrame 壳子，保留 frm_buf 直到下游用完

        out.hor_stride = hor_stride;
        out.ver_stride = ver_stride;
        out.dma_fd     = mpp_buffer_get_fd(frm_buf);
        out.vaddr      = mpp_buffer_get_ptr(frm_buf);
        out.size       = mpp_buffer_get_size(frm_buf);
        out.holder     = std::shared_ptr<void>(frm_buf, [](void* p) {
            mpp_buffer_put(p);
        });
    }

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
    nv12_buf_.clear();
    pkt_buf_size_ = 0;
    frm_buf_size_ = 0;
    width_        = 0;
    height_       = 0;
    logged_info_  = false;
}
