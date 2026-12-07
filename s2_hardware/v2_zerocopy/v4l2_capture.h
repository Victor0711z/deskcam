#pragma once
// =============================================================
// v4l2_capture.h — 摄像头采集模块（直接复用自 S1）
//
// 只对外暴露：
//   1. CaptureConfig：打开摄像头需要的参数
//   2. V4L2Capture：打开、关闭、拿一帧、还一帧
// 具体怎么调 V4L2 ioctl / mmap，全部藏在 v4l2_capture.cpp 里。
// =============================================================

#include "frame.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// 采集参数配置
struct CaptureConfig {
    std::string device =
        "/dev/v4l/by-id/usb-046d_C270_HD_WEBCAM_200901010001-video-index0";
    int width        = 1280;
    int height       = 720;
    int fps          = 30;
    int buffer_count = 4;   // 申请几个 V4L2 缓冲区（“篮子”）
};

class V4L2Capture {
public:
    V4L2Capture() = default;
    ~V4L2Capture();   // 对象销毁时自动调用 close()，防止忘记释放资源

    // 禁止拷贝：一个摄像头连接（fd）不能被复制成两份，否则会被重复关闭
    V4L2Capture(const V4L2Capture&)            = delete;
    V4L2Capture& operator=(const V4L2Capture&) = delete;

    // 打开摄像头并开始采集（①打开 → ②设格式/帧率 → ③申请 → ④映射 → ⑤入队 → ⑥开始）
    bool open(const CaptureConfig& cfg);

    // 停止采集、取消映射、关闭 fd（重复调用也是安全的）
    void close();

    // 返回摄像头的 fd，供外层 main() 放进 poll() 里监听
    int  fd() const      { return fd_; }
    bool is_open() const { return fd_ >= 0; }
    int  width() const   { return width_; }
    int  height() const  { return height_; }

    // 拿回一帧装好数据的“篮子”（VIDIOC_DQBUF），信息填进 out
    bool acquire_frame(Frame& out);

    // 用完后把“篮子”还给驱动（VIDIOC_QBUF）
    bool release_frame(const Frame& frame);

private:
    struct MappedBuffer {
        void*  addr = nullptr;
        size_t len  = 0;
    };

    int                       fd_        = -1;
    bool                      streaming_ = false;
    int                       width_     = 0;
    int                       height_    = 0;
    uint64_t                  frame_id_  = 0;
    std::vector<MappedBuffer> buffers_;
};
