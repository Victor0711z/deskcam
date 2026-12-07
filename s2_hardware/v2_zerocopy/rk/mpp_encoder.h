#pragma once
// =============================================================
// rk/mpp_encoder.h — RK3588 MPP 硬件 H.264 编码模块（纯 V2 零拷贝版）
//
// 和 V1 的唯一区别：
//   不再申请自己的输入显存 frm_buf_，也不做 CPU memcpy！
//   直接凭解码器递过来的 Frame::dma_fd，用 mpp_buffer_import_with_tag
//   把同一块物理显存导入编码器硬件，实现真正的 0 字节拷贝。
// =============================================================

#include "../codec_interfaces.h"

#include <cstdint>
#include <vector>

struct MppApi_t;
typedef struct MppApi_t MppApi;
typedef void* MppCtx;
typedef void* MppEncCfg;

class MppEncoder : public IEncoder {
public:
    MppEncoder() = default;
    ~MppEncoder() override;

    MppEncoder(const MppEncoder&)            = delete;
    MppEncoder& operator=(const MppEncoder&) = delete;

    bool init(const EncoderConfig& cfg) override;
    std::vector<EncodedPacket> encode(const Frame& raw_frame) override;
    std::vector<uint8_t> extradata() const override { return extradata_; }
    void close() override;
    const char* name() const override { return "mpp_h264_zerocopy"; }

private:
    MppCtx               ctx_        = nullptr;
    MppApi*              mpi_        = nullptr;
    MppEncCfg            enc_cfg_    = nullptr;
    EncoderConfig        cfg_{};
    int                  hor_stride_ = 0;
    int                  ver_stride_ = 0;
    std::vector<uint8_t> extradata_;  // SPS + PPS 全局头
};
