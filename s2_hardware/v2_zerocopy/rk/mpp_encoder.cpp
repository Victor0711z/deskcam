// =============================================================
// rk/mpp_encoder.cpp — RK3588 MPP 硬件 H.264 编码（纯 V2 DMA-BUF 零拷贝版）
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

}  // namespace

MppEncoder::~MppEncoder() {
    close();
}

bool MppEncoder::init(const EncoderConfig& cfg) {
    close();
    cfg_        = cfg;
    hor_stride_ = align16(cfg_.width);
    ver_stride_ = align16(cfg_.height);

    // 1. 创建并初始化 MPP H.264 硬件编码器
    MPP_RET ret = mpp_create(&ctx_, &mpi_);
    if (ret != MPP_OK) {
        printf("[MppEncoder] mpp_create 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    RK_S64 timeout_ms = 100;
    mpi_->control(ctx_, MPP_SET_INPUT_TIMEOUT, &timeout_ms);
    mpi_->control(ctx_, MPP_SET_OUTPUT_TIMEOUT, &timeout_ms);

    ret = mpp_init(ctx_, MPP_CTX_ENC, MPP_VIDEO_CodingAVC);
    if (ret != MPP_OK) {
        printf("[MppEncoder] mpp_init(AVC) 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    // 2. 配置编码参数（与 V0/V1 完全一致：4 Mbps CBR、GOP 30、无 B 帧、Main Profile）
    ret = mpp_enc_cfg_init(&enc_cfg_);
    if (ret != MPP_OK) {
        close();
        return false;
    }
    mpi_->control(ctx_, MPP_ENC_GET_CFG, enc_cfg_);

    mpp_enc_cfg_set_s32(enc_cfg_, "prep:width",      cfg_.width);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:height",     cfg_.height);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:hor_stride", hor_stride_);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:ver_stride", ver_stride_);
    mpp_enc_cfg_set_s32(enc_cfg_, "prep:format",     MPP_FMT_YUV420SP);

    const int bps = cfg_.bitrate_kbps * 1000;
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:mode",
                        cfg_.cbr ? MPP_ENC_RC_MODE_CBR : MPP_ENC_RC_MODE_VBR);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:bps_target",    bps);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:bps_max",       bps * 17 / 16);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:bps_min",       bps * 15 / 16);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_in_flex",   0);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_in_num",    cfg_.fps);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_in_denorm", 1);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_out_flex",  0);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_out_num",   cfg_.fps);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:fps_out_denorm", 1);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:gop",           cfg_.gop);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_init",       26);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_min",        10);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_max",        51);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_min_i",      10);
    mpp_enc_cfg_set_s32(enc_cfg_, "rc:qp_max_i",      51);

    mpp_enc_cfg_set_s32(enc_cfg_, "codec:type",       MPP_VIDEO_CodingAVC);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:profile",     77);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:level",       40);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:cabac_en",    1);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:cabac_idc",   0);
    mpp_enc_cfg_set_s32(enc_cfg_, "h264:trans8x8",    0);

    ret = mpi_->control(ctx_, MPP_ENC_SET_CFG, enc_cfg_);
    if (ret != MPP_OK) {
        printf("[MppEncoder] MPP_ENC_SET_CFG 失败（ret=%d）\n", ret);
        close();
        return false;
    }

    MppEncHeaderMode hdr_mode = MPP_ENC_HEADER_MODE_EACH_IDR;
    mpi_->control(ctx_, MPP_ENC_SET_HEADER_MODE, &hdr_mode);

    // 3. 提取 SPS/PPS 全局头存入 extradata_（供 RtspPusher 写入 SDP）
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

    // 注意：和 V1 相比，V2 甚至不需要申请输入显存 frm_buf_！
    printf("[MppEncoder] RK3588 MPP H.264 硬编初始化成功（%dx%d@%dfps, %d kbps %s, GOP=%d, V2 零拷贝导入）\n",
           cfg_.width, cfg_.height, cfg_.fps,
           cfg_.bitrate_kbps, cfg_.cbr ? "CBR" : "VBR", cfg_.gop);
    return true;
}

std::vector<EncodedPacket> MppEncoder::encode(const Frame& raw_frame) {
    std::vector<EncodedPacket> result;
    if (!ctx_ || !mpi_ || raw_frame.dma_fd < 0 || raw_frame.fmt != PixelFormat::NV12) {
        return result;
    }

    // ==================== V2 零拷贝核心代码（输入侧）====================
    // 不做任何 memcpy！凭解码器给的 dma_fd（取货单），通过 mpp_buffer_import_with_tag
    // 包装成外部 DMA 缓冲区 ext_buf，直接喂给硬件编码器原地读取同一块物理显存。
    // ==================================================================
    MppBufferInfo info;
    std::memset(&info, 0, sizeof(info));
    info.type = MPP_BUFFER_TYPE_EXT_DMA;
    info.size = raw_frame.size;
    info.fd   = raw_frame.dma_fd;

    MppBuffer ext_buf = nullptr;
    MPP_RET ret = mpp_buffer_import_with_tag(nullptr, &info, &ext_buf,
                                             "MppEncoder", __FUNCTION__);
    if (ret != MPP_OK || !ext_buf) {
        printf("[MppEncoder] 导入 DMA-BUF fd=%d 失败（ret=%d）\n", raw_frame.dma_fd, ret);
        return result;
    }

    // 2. 把导入的 ext_buf 挂到 MppFrame，送入硬件编码器
    MppFrame mpp_frame = nullptr;
    if (mpp_frame_init(&mpp_frame) != MPP_OK) {
        mpp_buffer_put(ext_buf);
        return result;
    }
    mpp_frame_set_width(mpp_frame, raw_frame.width);
    mpp_frame_set_height(mpp_frame, raw_frame.height);
    mpp_frame_set_hor_stride(mpp_frame, raw_frame.hor_stride);
    mpp_frame_set_ver_stride(mpp_frame, raw_frame.ver_stride);
    mpp_frame_set_fmt(mpp_frame, MPP_FMT_YUV420SP);
    mpp_frame_set_pts(mpp_frame, raw_frame.ts_us);
    mpp_frame_set_eos(mpp_frame, 0);
    mpp_frame_set_buffer(mpp_frame, ext_buf);

    ret = mpi_->encode_put_frame(ctx_, mpp_frame);
    mpp_frame_deinit(&mpp_frame);
    if (ret != MPP_OK) {
        printf("[MppEncoder] encode_put_frame 失败（ret=%d）\n", ret);
        mpp_buffer_put(ext_buf);
        return result;
    }

    // 3. 取回编好的 H.264 数据包
    MppPacket mpp_pkt = nullptr;
    ret = mpi_->encode_get_packet(ctx_, &mpp_pkt);

    // 硬件已经读完这块显存：解除本次导入包装（底层显存由 raw_frame.holder 在帧析构时归还解码池）
    mpp_buffer_put(ext_buf);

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
