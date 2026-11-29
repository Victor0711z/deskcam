// =============================================================
// S1 视频采集与显示（当前进度：第 1 步，采集并保存 jpg）
//
// 编译：g++ -O2 -Wall -std=c++17 main.cpp -o cam
// 运行：./cam                 （默认用 C270 的 by-id 路径）
//       ./cam /dev/video1     （也可以自己指定设备）
//
// 整个程序从上往下按顺序执行 8 步：
//   ① 打开  ② 设格式  ③ 申请缓冲区  ④ 映射  ⑤ 交给驱动
//   ⑥ 开始  ⑦ 循环拿帧存文件  ⑧ 停止释放
// =============================================================

// ---------- 第 0 部分：头文件 ----------
#include <linux/videodev2.h>  // V4L2 的结构体和命令（系统自带）
#include <sys/ioctl.h>        // ioctl()
#include <sys/mman.h>         // mmap() / munmap()
#include <fcntl.h>            // open()
#include <unistd.h>           // close()
#include <poll.h>             // poll()：等待新的一帧
#include <cerrno>             // errno
#include <cstdio>             // printf / fopen / fwrite / perror
#include <cstring>            // memset

// ---------- 可以改的参数 ----------
const char* DEFAULT_DEVICE =
    "/dev/v4l/by-id/usb-046d_C270_HD_WEBCAM_200901010001-video-index0";
const int WIDTH       = 1280;
const int HEIGHT      = 720;
const int FPS         = 30;
const int BUFFER_NUM  = 4;    // 4 个"篮子"
const int FRAME_COUNT = 60;   // 一共存多少帧

// 一个小工具：调用 ioctl，如果被信号打断（EINTR）就再试一次
int xioctl(int fd, unsigned long request, void* arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

int main(int argc, char** argv) {
    const char* device = (argc > 1) ? argv[1] : DEFAULT_DEVICE;

    // =========================================================
    // ① 打开摄像头，得到 fd（摄像头的"编号"）
    // =========================================================
    int fd = open(device, O_RDWR);
    if (fd < 0) {
        perror("open");
        printf("打不开 %s，用 v4l2-ctl --list-devices 看看 C270 是哪个设备\n", device);
        return 1;
    }
    printf("① 打开成功：%s，fd = %d\n", device, fd);

    // =========================================================
    // ② 设置格式：MJPEG，1280x720
    // =========================================================
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type                = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width       = WIDTH;
    fmt.fmt.pix.height      = HEIGHT;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.fmt.pix.field       = V4L2_FIELD_NONE;
    if (xioctl(fd, VIDIOC_S_FMT, &fmt) < 0) {
        perror("VIDIOC_S_FMT");
        return 1;
    }
    // 驱动可能会改成它支持的值，所以要看它实际给了什么
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG) {
        printf("驱动没有给 MJPEG，退出\n");
        return 1;
    }
    printf("② 格式：%ux%u MJPEG\n", fmt.fmt.pix.width, fmt.fmt.pix.height);

    // 设置帧率 30fps（timeperframe = 1/30 秒）
    struct v4l2_streamparm parm;
    memset(&parm, 0, sizeof(parm));
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    parm.parm.capture.timeperframe.numerator   = 1;
    parm.parm.capture.timeperframe.denominator = FPS;
    if (xioctl(fd, VIDIOC_S_PARM, &parm) < 0) {
        perror("VIDIOC_S_PARM");  // 帧率设置失败不致命，继续
    } else {
        printf("   帧率：%u/%u 秒一帧\n",
               parm.parm.capture.timeperframe.numerator,
               parm.parm.capture.timeperframe.denominator);
    }

    // =========================================================
    // ③ 申请缓冲区（篮子），用 mmap 方式
    // =========================================================
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count  = BUFFER_NUM;
    req.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0) {
        perror("VIDIOC_REQBUFS");
        return 1;
    }
    int buf_count = req.count;  // 驱动实际给了几个
    if (buf_count > BUFFER_NUM) buf_count = BUFFER_NUM;
    printf("③ 驱动给了 %d 个缓冲区\n", buf_count);

    // =========================================================
    // ④ 映射：问每个篮子在哪、多大，然后 mmap 到我们的程序里
    // =========================================================
    void*  buf_addr[BUFFER_NUM];
    size_t buf_len[BUFFER_NUM];

    for (int i = 0; i < buf_count; i++) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        if (xioctl(fd, VIDIOC_QUERYBUF, &buf) < 0) {
            perror("VIDIOC_QUERYBUF");
            return 1;
        }

        buf_len[i]  = buf.length;
        buf_addr[i] = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE,
                           MAP_SHARED, fd, buf.m.offset);
        if (buf_addr[i] == MAP_FAILED) {
            perror("mmap");
            return 1;
        }
        printf("④ 缓冲区 %d：大小 %zu 字节，地址 %p\n", i, buf_len[i], buf_addr[i]);
    }

    // =========================================================
    // ⑤ 把所有空篮子交给驱动（QBUF）
    // =========================================================
    for (int i = 0; i < buf_count; i++) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        if (xioctl(fd, VIDIOC_QBUF, &buf) < 0) {
            perror("VIDIOC_QBUF");
            return 1;
        }
    }
    printf("⑤ %d 个空缓冲区已交给驱动\n", buf_count);

    // =========================================================
    // ⑥ 开始采集
    // =========================================================
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd, VIDIOC_STREAMON, &type) < 0) {
        perror("VIDIOC_STREAMON");
        return 1;
    }
    printf("⑥ 开始采集\n\n");

    // =========================================================
    // ⑦ 循环：等新帧 → 拿回来（DQBUF）→ 写文件 → 还回去（QBUF）
    // =========================================================
    long long last_us = 0;

    for (int n = 0; n < FRAME_COUNT; n++) {
        // 等待有新的一帧，最多等 2 秒
        struct pollfd pfd;
        pfd.fd     = fd;
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, 2000);
        if (pr == 0) {
            printf("等了 2 秒没有新帧，退出\n");
            break;
        }
        if (pr < 0) {
            perror("poll");
            break;
        }

        // 拿回一个装好图片的篮子
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd, VIDIOC_DQBUF, &buf) < 0) {
            perror("VIDIOC_DQBUF");
            break;
        }

        // 驱动写回的信息：第几个篮子、这张图多大、什么时候拍的
        long long ts_us = (long long)buf.timestamp.tv_sec * 1000000
                        + buf.timestamp.tv_usec;
        double interval_ms = (last_us == 0) ? 0.0 : (ts_us - last_us) / 1000.0;
        last_us = ts_us;

        printf("帧 %2d：缓冲区 %u，大小 %6u 字节，和上一帧间隔 %6.2f ms\n",
               n, buf.index, buf.bytesused, interval_ms);

        // 写成 jpg 文件。注意用 bytesused（这张图实际大小），不是 buf_len
        char filename[64];
        snprintf(filename, sizeof(filename), "frame_%02d.jpg", n);
        FILE* f = fopen(filename, "wb");
        if (f) {
            fwrite(buf_addr[buf.index], 1, buf.bytesused, f);
            fclose(f);
        } else {
            perror("fopen");
        }

        // 用完了，把篮子还给驱动
        if (xioctl(fd, VIDIOC_QBUF, &buf) < 0) {
            perror("VIDIOC_QBUF");
            break;
        }
    }

    // =========================================================
    // ⑧ 停止、释放内存、关闭设备（和前面的顺序反过来）
    // =========================================================
    xioctl(fd, VIDIOC_STREAMOFF, &type);
    for (int i = 0; i < buf_count; i++) {
        munmap(buf_addr[i], buf_len[i]);
    }
    close(fd);
    printf("\n⑧ 结束。用图片查看器打开 frame_00.jpg ~ frame_09.jpg 看看\n");
    return 0;
}
