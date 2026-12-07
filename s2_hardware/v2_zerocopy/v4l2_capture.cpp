// =============================================================
// v4l2_capture.cpp — 摄像头采集模块的实现（直接复用自 S1）
//
// 这个文件只负责和 Linux V4L2 驱动打交道，不知道编解码和推流的存在。
// =============================================================

#include "v4l2_capture.h"

#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

int xioctl(int fd, unsigned long request, void* arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

int64_t now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

}  // namespace

V4L2Capture::~V4L2Capture() {
    close();
}

bool V4L2Capture::open(const CaptureConfig& cfg) {
    close();

    // ① 打开摄像头设备，得到 fd
    fd_ = ::open(cfg.device.c_str(), O_RDWR);
    if (fd_ < 0) {
        perror("open");
        printf("[V4L2] 打不开 %s，用 v4l2-ctl --list-devices 检查摄像头设备\n",
               cfg.device.c_str());
        return false;
    }
    printf("[V4L2] 打开成功：%s（fd=%d）\n", cfg.device.c_str(), fd_);

    // ② 设置格式：MJPEG + 分辨率
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type                = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width       = cfg.width;
    fmt.fmt.pix.height      = cfg.height;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.fmt.pix.field       = V4L2_FIELD_NONE;
    if (xioctl(fd_, VIDIOC_S_FMT, &fmt) < 0) {
        perror("VIDIOC_S_FMT");
        close();
        return false;
    }
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG) {
        printf("[V4L2] 驱动没有给 MJPEG，退出\n");
        close();
        return false;
    }
    width_  = static_cast<int>(fmt.fmt.pix.width);
    height_ = static_cast<int>(fmt.fmt.pix.height);
    printf("[V4L2] 格式：%dx%d MJPEG\n", width_, height_);

    // 设置帧率（timeperframe = 1 / fps 秒）
    struct v4l2_streamparm parm;
    memset(&parm, 0, sizeof(parm));
    parm.type                                  = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    parm.parm.capture.timeperframe.numerator   = 1;
    parm.parm.capture.timeperframe.denominator = cfg.fps;
    if (xioctl(fd_, VIDIOC_S_PARM, &parm) < 0) {
        perror("VIDIOC_S_PARM");
    } else {
        printf("[V4L2] 帧率：%u/%u 秒一帧\n",
               parm.parm.capture.timeperframe.numerator,
               parm.parm.capture.timeperframe.denominator);
    }

    // 关闭“曝光优先”：防止暗光下摄像头自动降到 15fps
    struct v4l2_control ctrl;
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.id    = V4L2_CID_EXPOSURE_AUTO_PRIORITY;
    ctrl.value = 0;
    if (xioctl(fd_, VIDIOC_S_CTRL, &ctrl) < 0) {
        perror("[V4L2] 关闭曝光优先失败（不影响运行）");
    } else {
        printf("[V4L2] 已关闭曝光优先，保持 %dfps\n", cfg.fps);
    }

    // ③ 申请 mmap 缓冲区
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count  = cfg.buffer_count;
    req.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd_, VIDIOC_REQBUFS, &req) < 0) {
        perror("VIDIOC_REQBUFS");
        close();
        return false;
    }
    int buf_count = static_cast<int>(req.count);

    // ④ 映射缓冲区到用户空间
    buffers_.resize(buf_count);
    for (int i = 0; i < buf_count; i++) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        if (xioctl(fd_, VIDIOC_QUERYBUF, &buf) < 0) {
            perror("VIDIOC_QUERYBUF");
            close();
            return false;
        }
        void* addr = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE,
                          MAP_SHARED, fd_, buf.m.offset);
        if (addr == MAP_FAILED) {
            perror("mmap");
            close();
            return false;
        }
        buffers_[i].addr = addr;
        buffers_[i].len  = buf.length;
    }

    // ⑤ 所有空篮子入队（QBUF）
    for (int i = 0; i < buf_count; i++) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        if (xioctl(fd_, VIDIOC_QBUF, &buf) < 0) {
            perror("VIDIOC_QBUF");
            close();
            return false;
        }
    }

    // ⑥ 开始采集
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd_, VIDIOC_STREAMON, &type) < 0) {
        perror("VIDIOC_STREAMON");
        close();
        return false;
    }
    streaming_ = true;
    printf("[V4L2] 开始采集（%d 个 mmap 缓冲区）\n", buf_count);
    return true;
}

void V4L2Capture::close() {
    if (streaming_ && fd_ >= 0) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(fd_, VIDIOC_STREAMOFF, &type);
        streaming_ = false;
    }
    for (auto& b : buffers_) {
        if (b.addr != nullptr && b.addr != MAP_FAILED) {
            munmap(b.addr, b.len);
        }
    }
    buffers_.clear();

    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    width_  = 0;
    height_ = 0;
}

bool V4L2Capture::acquire_frame(Frame& out) {
    if (fd_ < 0 || !streaming_) return false;

    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd_, VIDIOC_DQBUF, &buf) < 0) {
        perror("VIDIOC_DQBUF");
        return false;
    }
    if (buf.index >= buffers_.size()) {
        printf("[V4L2] VIDIOC_DQBUF 返回越界 index: %u\n", buf.index);
        return false;
    }

    frame_id_++;
    out.frame_id   = frame_id_;
    out.ts_us      = now_us();
    out.width      = width_;
    out.height     = height_;
    out.hor_stride = width_;
    out.ver_stride = height_;
    out.fmt        = PixelFormat::MJPEG;
    out.dma_fd     = -1;
    out.vaddr      = buffers_[buf.index].addr;
    out.size       = buf.bytesused;
    out.buf_index  = static_cast<int>(buf.index);
    out.holder.reset();
    return true;
}

bool V4L2Capture::release_frame(const Frame& frame) {
    if (fd_ < 0 || !streaming_ || frame.buf_index < 0) return false;

    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index  = static_cast<uint32_t>(frame.buf_index);
    if (xioctl(fd_, VIDIOC_QBUF, &buf) < 0) {
        perror("VIDIOC_QBUF");
        return false;
    }
    return true;
}
