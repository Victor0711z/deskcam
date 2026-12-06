// =============================================================
// rk/mpp_encoder.cpp — RK3588 MPP 硬件 H.264 编码模块实现（V1 普通内存拷贝版）
// =============================================================

#include "mpp_encoder.h"

extern "C" {
#include <rockchip/rk_mpi.h>
#include <rockchip/rk_venc_cfg.h>
}

#include <cstdio>
#include <cstring>

namespace {

int align16(int v) {
    return (v + 15) & ~15;
}

// 把紧凑 NV12（w x h）拷入带 16 字节对齐步长的 MPP 硬件缓冲区
void copy_nv12_to_strided(const uint8_t* src, uint8_t* dst,
                          int w, int h, int hor_stride, int ver_stride) {
    if (hor_stride == w && ver_stride == h) {
        std::memcpy(dst, src, static_cast<size_t>(w) * h * 3 / 2);
        return;
    }
    for (int y = 0; y < h; y++) {
        std::memcpy(dst + static_cast<size_t>(y) * hor_stride,
                    src + static_cast<size_t>(y) * w,
                    static_cast<size_t>(w));
    }
    const uint8_t* src_uv = src + static_cast<size_t>(w) * h;
    uint8_t*       dst_uv = dst + static_cast<size_t>(hor_stride) * ver_stride;
    for (int y = 0; y < h / 2; y++) {
        std::memcpy(dst_uv + static_cast<size_t>(y) * hor_stride,
                    src_uv + static_cast<size_t>(y) * w,
                    static_cast<size_t>(w));
    }
}

}  // namespace

MppEncoder::~MppEncoder() {
    close();
}

bool MppEncoder::init(const EncoderConfig& cfg) {
    close();
    cfg_        = cfg;
    hor_stride_ = align16(cfg_.width);
    ver_stride_ = align16(cfg_.height);
    frame_size_ = static_cast<size_t>(hor_stride_) * ver_stride_ * 3 / 2;

    // 1. 创建 MPP 编码上下文
    MPP_RET ret = mpp_create(&ctx_, &mpi_);
    if (ret != MPP_OK) {
        printf("[MppEncoder] mpp_create 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    // 2. 设置收发超时（100 ms）
    RK_S64 timeout_ms = 100;
    mpi_->control(ctx_, MPP_SET_INPUT_TIMEOUT, &timeout_ms);
    mpi_->control(ctx_, MPP_SET_OUTPUT_TIMEOUT, &timeout_ms);

    // 3. 初始化为 H.264（AVC）硬件编码器
    ret = mpp_init(ctx_, MPP_CTX_ENC, MPP_VIDEO_CodingAVC);
    if (ret != MPP_OK) {
        printf("[MppEncoder] mpp_init(AVC) 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    // 4. 配置编码参数（严格对齐对照实验：4 Mbps CBR、GOP 30、无 B 帧、Main Profile）
    ret = mpp_enc_cfg_init(&enc_cfg_);
    if (ret != MPP_OK) {
        printf("[MppEncoder] mpp_enc_cfg_init 失败（ret=%d）\n", ret);
        close();
        return false;
    }
    mpi_->control(ctx_, MPP_ENC_GET_CFG, enc_cfg_);

    // 输入预处理（prep）
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:width",      cfg_.width);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:height",     cfg_.height);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:hor_stride", hor_stride_);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:ver_stride", ver_stride_);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:format",     MPP_FMT_YUV420SP);

    // 码率控制（rc）
    const int bps = cfg_.bitrate_kbps * 1000;
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:mode",
                        cfg_.cbr ? MPP_ENC_RC_MODE_CBR : MPP_ENC_RC_MODE_VBR);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:bps_target",   bps);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:bps_max",      bps * 17 / 16);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:bps_min",      bps * 15 / 16);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_in_flex",  0);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_in_num",   cfg_.fps);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_in_denorm", 1);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_out_flex", 0);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_out_num",  cfg_.fps);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_out_denorm", 1);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:gop",          cfg_.gop);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_init",      26);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_min",       10);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_max",       51);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_min_i",     10);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_max_i",     51);

    // H.264 编码规格（Main Profile = 77，Level 4.0，兼容所有浏览器 WebRTC）
    mpp_enc_cfg_set_s32(enc_cfg_, "codec:type",      MPP_VIDEO_CodingAVC);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:profile",    77);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:level",      40);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:cabac_en",   1);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:cabac_idc",  0);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:trans8x8",   0);

    ret = mpi_->control(ctx_, MPP_ENC_SET_CFG, enc_cfg_);
    if (ret != MPP_OK) {
        printf("[MppEncoder] MPP_ENC_SET_CFG 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    // 5. 每个 IDR 关键帧前都附带 SPS/PPS（方便浏览器随时接入秒播）
    MppEncHeaderMode hdr_mode = MPP_ENC_HEADER_MODE_EACH_IDR;
    mpi_->control(ctx_, MPP_ENC_SET_HEADER_MODE, &hdr_mode);

    // 6. 申请 V1 输入帧用的硬件缓冲区（DRM/DMA-BUF）
    ret = mpp_buffer_group_get_internal(&buf_grp_, MPP_BUFFER_TYPE_DRM);
    if (ret != MPP_OK) {
        printf("[MppEncoder] mpp_buffer_group_get_internal 失败（ret=%d）\n", ret);
        close();
        return false;
    }
    ret = mpp_buffer_get(buf_grp_, &frm_buf_, frame_size_);
    if (ret != MPP_OK) {
        printf("[MppEncoder] 申请编码输入缓冲失败（size=%zu, ret=%d）\n", frame_size_, ret);
        close();
        return false;
    }

    // 7. 读取 SPS/PPS 全局头存入 extradata_（供 RtspPusher 写入 SDP）
    std::vector<uint8_t> hdr_tmp(1024, 0);
    MppPacket hdr_pkt = nullptr;
    if (mpp_packet_init(&hdr_pkt, hdr_tmp.data(), hdr_tmp.size()) == MPP_OK) {
        mpp_packet_set_length(hdr_pkt, 0);
        if (mpi_->control(ctx_, MPP_ENC_GET_HDR_SYNC, hdr_pkt) == MPP_OK) {
            const uint8_t* ptr = static_cast<const uint8_t*>(mpp_packet_get_pos(hdr_pkt));
            const size_t   len = mpp_packet_get_length(hdr_pkt);
            extradata_.assign(ptr, ptr + len);
        }
        mpp_packet_deinit(&hdr_pkt);
    }

    printf("[MppEncoder] RK3588 MPP H.264 硬编初始化成功（%dx%d@%dfps, stride=%dx%d, %d kbps %s, GOP=%d, extradata=%zu B）\n",
           cfg_.width, cfg_.height, cfg_.fps,
           hor_stride_, ver_stride_,
           cfg_.bitrate_kbps, cfg_.cbr ? "CBR" : "VBR",
           cfg_.gop, extradata_.size());
    return true;
}

std::vector<EncodedPacket> MppEncoder::encode(const Frame& raw_frame) {
    std::vector<EncodedPacket> result;
    if (!ctx_ || !mpi_ || !frm_buf_ || !raw_frame.vaddr || raw_frame.fmt != PixelFormat::NV12) {
        return result;
    }

    // 1. V1 普通内存拷贝模式：把 CPU 内存中的 NV12 拷贝到编码器硬件缓冲 frm_buf_
    uint8_t* dst = static_cast<uint8_t*>(mpp_buffer_get_ptr(frm_buf_));
    copy_nv12_to_strided(static_cast<const uint8_t*>(raw_frame.vaddr), dst,
                         raw_frame.width, raw_frame.height,
                         hor_stride_, ver_stride_);

    // 2. 组装 MppFrame 并送入硬件编码器
    MppFrame mpp_frame = nullptr;
    if (mpp_frame_init(&mpp_frame) != MPP_OK) {
        return result;
    }
    mpp_frame_set_width(mpp_frame, raw_frame.width);
    mpp_frame_set_height(mpp_frame, raw_frame.height);
    mpp_frame_set_hor_stride(mpp_frame, hor_stride_);
    mpp_frame_set_ver_stride(mpp_frame, ver_stride_);
    mpp_frame_set_fmt(mpp_frame, MPP_FMT_YUV420SP);
    mpp_frame_set_pts(mpp_frame, raw_frame.ts_us);
    mpp_frame_set_eos(mpp_frame, 0);
    mpp_frame_set_buffer(mpp_frame, frm_buf_);

    MPP_RET ret = mpi_->encode_put_frame(ctx_, mpp_frame);
    mpp_frame_deinit(&mpp_frame);
    if (ret != MPP_OK) {
        printf("[MppEncoder] encode_put_frame 失败（ret=%d）\n", ret);
        return result;
    }

    // 3. 从硬件编码器取回编好的 H.264 MppPacket
    MppPacket mpp_pkt = nullptr;
    ret = mpi_->encode_get_packet(ctx_, &mpp_pkt);
    if (ret != MPP_OK || !mpp_pkt) {
        printf("[MppEncoder] encode_get_packet 失败（ret=%d）\n", ret);
        return result;
    }

    const uint8_t* ptr = static_cast<const uint8_t*>(mpp_packet_get_pos(mpp_pkt));
    const size_t   len = mpp_packet_get_length(mpp_pkt);

    if (ptr && len > 0) {
        EncodedPacket pkt;
        pkt.frame_id = raw_frame.frame_id;
        pkt.ts_us    = raw_frame.ts_us;
        pkt.data.assign(ptr, ptr + len);

        MppMeta meta = mpp_packet_get_meta(mpp_pkt);
        RK_S32 is_intra = 0;
        if (meta) {
            mpp_meta_get_s32(meta, KEY_OUTPUT_INTRA, &is_intra);
        }
        pkt.keyframe = (is_intra != 0);
        result.push_back(std::move(pkt));
    }

    mpp_packet_deinit(&mpp_pkt);
    return result;
}

void MppEncoder::close() {
    if (frm_buf_) {
        mpp_buffer_put(frm_buf_);
        frm_buf_ = nullptr;
    }
    if (buf_grp_) {
        mpp_buffer_group_put(buf_grp_);
        buf_grp_ = nullptr;
    }
    if (enc_cfg_) {
        mpp_enc_cfg_deinit(enc_cfg_);
        enc_cfg_ = nullptr;
    }
    if (ctx_) {
        mpp_destroy(ctx_);
        ctx_ = nullptr;
        mpi_ = nullptr;
    }
    extradata_.clear();
}
