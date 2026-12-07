#pragma once
// =============================================================
// rk/mpp_encoder.h — RK3588 MPP 硬件 H.264 编码模块
//
// 角色：硬件打包引擎（调用 RK3588 内置 VPU H.264 硬编）
//   输入：原始像素帧（Frame, PixelFormat::NV12）
//   输出：H.264 编码数据包（EncodedPacket）
//
// 对照实验统一参数（与 V0 x264 完全一致）：
//   4 Mbps CBR、GOP 30、无 B 帧、Main Profile、每个 IDR 关键帧带 SPS/PPS
// =============================================================

#include "../codec_interfaces.h"

#include <cstdint>
#include <vector>

struct MppApi_t;
typedef struct MppApi_t MppApi;
typedef void* MppCtx;
typedef void* MppBuffer;
typedef void* MppBufferGroup;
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
    const char* name() const override { return "mpp_h264"; }

private:
    MppCtx               ctx_        = nullptr;
    MppApi*              mpi_        = nullptr;
    MppEncCfg            enc_cfg_    = nullptr;
    MppBufferGroup       buf_grp_    = nullptr;
    MppBuffer            frm_buf_    = nullptr;  // V1 普通内存拷贝模式输入缓冲
    EncoderConfig        cfg_{};
    int                  hor_stride_ = 0;
    int                  ver_stride_ = 0;
    size_t               frame_size_ = 0;
    std::vector<uint8_t> extradata_;             // SPS + PPS 全局头
};
