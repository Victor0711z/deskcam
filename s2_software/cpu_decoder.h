#pragma once
// =============================================================
// cpu_decoder.h — CPU 软件解码模块（封装 libjpeg-turbo）
//
// 角色：拆箱工人
//   输入：V4L2 采回来的 MJPEG 压缩帧（Frame, PixelFormat::MJPEG）
//   输出：解开后的原始像素（Frame, PixelFormat::I420 / YUV 4:2:0）
//
// 说明：
//   1. 第一帧会用 tjDecompressHeader3 打印 C270 JPEG 的真实色彩采样格式
//      （确认是 4:2:2 还是 4:2:0）。
//   2. 若摄像头吐出的是 4:2:2，则自动下采样成 4:2:0（I420），确保后续
//      x264 编码出的 H.264 能被所有浏览器 WebRTC 正常播放。
// =============================================================

#include "codec_interfaces.h"

#include <cstdint>
#include <vector>

class CpuDecoder : public IDecoder {
public:
    CpuDecoder() = default;
    ~CpuDecoder() override;

    CpuDecoder(const CpuDecoder&)            = delete;
    CpuDecoder& operator=(const CpuDecoder&) = delete;

    bool init(int width, int height) override;
    std::optional<Frame> decode(const Frame& mjpeg) override;
    void close() override;
    const char* name() const override { return "cpu_turbojpeg"; }

private:
    void*                tj_handle_   = nullptr;  // tjhandle
    int                  width_       = 0;
    int                  height_      = 0;
    bool                 logged_info_ = false;    // 仅首帧打印一次格式信息

    // 复用输出缓冲，避免每秒 30 次申请/释放 1.38 MB 造成额外内存开销
    std::vector<uint8_t> i420_buf_;
    std::vector<uint8_t> uv_tmp_;
};
