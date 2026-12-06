#pragma once
// =============================================================
// x264_encoder.h — CPU 软件 H.264 编码模块（封装 libx264）
//
// 角色：重新打包工人
//   输入：解码后的原始像素帧（Frame, PixelFormat::I420）
//   输出：H.264 编码数据包（EncodedPacket）
//
// 对照实验统一参数：
//   preset = ultrafast，tune = zerolatency（低延迟、无 B 帧）
//   码率 = 4 Mbps，CBR，GOP = 30（每秒 1 个关键帧）
// =============================================================

#include "codec_interfaces.h"

#include <cstdint>

struct x264_t;  // 前置声明，避免把 x264.h 暴露到头文件外

class X264Encoder : public IEncoder {
public:
    X264Encoder() = default;
    ~X264Encoder() override;

    X264Encoder(const X264Encoder&)            = delete;
    X264Encoder& operator=(const X264Encoder&) = delete;

    bool init(const EncoderConfig& cfg) override;
    std::vector<EncodedPacket> encode(const Frame& raw_frame) override;
    std::vector<uint8_t> extradata() const override { return extradata_; }
    void close() override;
    const char* name() const override { return "cpu_x264"; }

private:
    x264_t*              enc_       = nullptr;
    EncoderConfig        cfg_{};
    int64_t              pts_       = 0;
    std::vector<uint8_t> extradata_;  // SPS + PPS 全局头（供 RTSP 推流初始化）
};
