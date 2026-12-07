#pragma once
// =============================================================
// codec_interfaces.h — 解码器与编码器的统一“菜单”（对应 PRD 7.2 节）
//
// 为什么要有这个文件？
//   现在 S2 软件版我们写 CpuDecoder（libjpeg-turbo）和 X264Encoder（x264）；
//   等软件版跑通后做硬件版，再写 MppDecoder 和 MppEncoder 继承同一个接口。
//   这样 main.cpp、RtspPusher、StatsLogger 一行都不用大改，
//   只需改命令行参数就能公平对比 CPU vs 硬件！
// =============================================================

#include "frame.h"

#include <optional>
#include <vector>

// 编码器统一参数（对照实验 V0–V3 全部用同一套默认值：4 Mbps、GOP 30、CBR、无 B 帧）
struct EncoderConfig {
    int width        = 1280;
    int height       = 720;
    int fps          = 30;
    int bitrate_kbps = 4000;  // 4 Mbps
    int gop          = 30;    // 每 30 帧（1 秒）一个关键帧
    bool cbr         = true;  // 恒定码率（CBR）
};

// 解码器统一接口：把 MJPEG 拆包成原始像素（如 I420 / NV12）
class IDecoder {
public:
    virtual ~IDecoder() = default;

    // 初始化解码器（如分配解码上下文、工作缓冲区）
    virtual bool init(int width, int height) = 0;

    // 输入一帧 MJPEG，返回解码后的像素 Frame；失败返回 std::nullopt
    virtual std::optional<Frame> decode(const Frame& mjpeg) = 0;

    // 释放资源
    virtual void close() = 0;

    // 返回当前实现名称（方便日志与 CSV 记录，例如 "cpu_turbojpeg"）
    virtual const char* name() const = 0;
};

// 编码器统一接口：把原始像素压成 H.264 数据包（EncodedPacket）
class IEncoder {
public:
    virtual ~IEncoder() = default;

    // 按统一参数初始化编码器
    virtual bool init(const EncoderConfig& cfg) = 0;

    // 输入一帧原始像素，输出 0 个或多个 H.264 编码包（低延迟无 B 帧模式下通常 1 进 1 出）
    virtual std::vector<EncodedPacket> encode(const Frame& raw_frame) = 0;

    // 获取全局编码头（SPS/PPS，某些推流封装初始化时需要；没有可返回空）
    virtual std::vector<uint8_t> extradata() const { return {}; }

    // 释放资源
    virtual void close() = 0;

    // 返回当前实现名称（例如 "cpu_x264"）
    virtual const char* name() const = 0;
};
