// =============================================================
// S1 视频采集与显示（当前进度：S1-2，MJPEG over HTTP 浏览器实时显示）
//
// 编译：g++ -O2 -Wall -std=c++17 main.cpp -o cam
// 运行：./cam                 （默认用 C270 的 by-id 路径）
//       ./cam /dev/video1     （也可以自己指定设备）
// 查看：电脑浏览器打开 http://板子的IP:8080
//       （板子 IP 用 hostname -I 查）
// 停止：Ctrl+C
//
// 和 S1-1 比，改了什么（代码里标了【S1-2】的地方）：
//   - 新增 HTTP 部分：打开 8080 端口，浏览器连上来就把照片一张张发过去
//   - 循环从"拿 N 帧"变成"一直跑，按 Ctrl+C 停"
//   - 拿到的照片不再存成文件，而是发给浏览器
//   - 每秒打印一次帧率
//
// 整个程序还是一个线程，从上往下按顺序执行：
//   ① 打开  ② 设格式  ③ 申请缓冲区  ④ 映射  ⑤ 交给驱动  ⑥ 开始
//   【S1-2】打开网络端口
//   ⑦ 循环：等事件 → 有浏览器连上就接进来 → 有新帧就发给浏览器
//   ⑧ 停止释放
// =============================================================

// ---------- 第 0 部分：头文件 ----------
#include <linux/videodev2.h>  // V4L2 的结构体和命令（系统自带）
#include <sys/ioctl.h>        // ioctl()
#include <sys/mman.h>         // mmap() / munmap()
#include <fcntl.h>            // open()
#include <unistd.h>           // close()
#include <poll.h>             // poll()：同时等摄像头和网络
#include <cerrno>             // errno
#include <cstdio>             // printf / perror / snprintf
#include <cstring>            // memset / strncmp / strlen
#include <csignal>            // 【S1-2】sigaction()：处理 Ctrl+C
#include <ctime>              // 【S1-2】clock_gettime()：计时
#include <sys/socket.h>       // 【S1-2】socket / bind / listen / accept / send
#include <netinet/in.h>       // 【S1-2】sockaddr_in（IP 地址和端口）
#include <sys/time.h>         // 【S1-2】timeval（设置超时）

// ---------- 可以改的参数 ----------
const char* DEFAULT_DEVICE =
    "/dev/v4l/by-id/usb-046d_C270_HD_WEBCAM_200901010001-video-index0";
const int WIDTH      = 1280;
const int HEIGHT     = 720;
const int FPS        = 30;
const int BUFFER_NUM = 4;          // 4 个"篮子"
const int HTTP_PORT  = 8080;       // 【S1-2】浏览器访问的端口
const int SEND_TIMEOUT_MS = 100;   // 【S1-2】发一帧最多等多久，超过就断开浏览器

// 【S1-2】网页内容：只有一个 <img>，它的地址是 /stream（视频流）
const char* INDEX_HTML =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<title>deskcam S1</title></head>"
    "<body style='margin:0;background:#000;text-align:center'>"
    "<img src='/stream' style='max-width:100%;height:auto'>"
    "</body></html>";

// 【S1-2】按 Ctrl+C 时，系统会调用 on_sigint，把 g_running 改成 0，主循环看到就退出
volatile sig_atomic_t g_running = 1;
void on_sigint(int) { g_running = 0; }

// 一个小工具：调用 ioctl，如果被信号打断（EINTR）就再试一次
int xioctl(int fd, unsigned long request, void* arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

// 【S1-2】现在的时间（微秒），用来算帧率
long long now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

// =============================================================
// 【S1-2】HTTP 部分
// =============================================================

// 把 len 个字节全部发出去。send 一次不一定发完，所以要循环发。
// 成功返回 true；出错或超时返回 false。
bool send_all(int fd, const void* data, size_t len) {
    const char* p = (const char*)data;
    while (len > 0) {
        // MSG_NOSIGNAL：浏览器关了的话，不要让程序收到 SIGPIPE 直接退出
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;  // 被打断，再试
            return false;                  // 超时或浏览器断开
        }
        p   += n;
        len -= n;
    }
    return true;
}

bool send_text(int fd, const char* text) {
    return send_all(fd, text, strlen(text));
}

// 打开网络端口，开始等浏览器连接。返回"监听用的 fd"，失败返回 -1
int http_listen(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);   // TCP
    if (fd < 0) { perror("socket"); return -1; }

    // 程序重启时，端口能马上再用（不然要等一会儿）
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);   // 接受任何网卡来的连接
    addr.sin_port        = htons(port);         // 端口号要转成网络字节序

    if (bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");   // 常见原因：端口被别的程序占了
        close(fd);
        return -1;
    }
    if (listen(fd, 4) < 0) {
        perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

// 有新的连接进来时调用。
// 浏览器打开网页时会连两次：
//   第 1 次要 "/"       → 我们发网页（HTML），然后断开
//   第 2 次要 "/stream" → 我们发响应头，然后一直发照片，这个连接留着
// 只支持 1 个看视频的浏览器：新的 /stream 连上来，就断开旧的。
void http_handle_new_connection(int listen_fd, int* stream_fd) {
    int c = accept(listen_fd, nullptr, nullptr);
    if (c < 0) return;

    // 收和发都设超时，防止某个浏览器卡住整个程序
    struct timeval tv;
    tv.tv_sec  = 0;
    tv.tv_usec = SEND_TIMEOUT_MS * 1000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    // 读浏览器发来的请求，第一行类似 "GET /stream HTTP/1.1"
    char req[1024];
    ssize_t n = recv(c, req, sizeof(req) - 1, 0);
    if (n <= 0) { close(c); return; }
    req[n] = '\0';

    if (strncmp(req, "GET /stream", 11) == 0) {
        // 视频流：先发响应头，告诉浏览器"后面会一直发图片，每张图用 --frame 隔开"
        const char* header =
            "HTTP/1.0 200 OK\r\n"
            "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
            "Cache-Control: no-cache\r\n"
            "Connection: close\r\n"
            "\r\n";
        if (!send_text(c, header)) { close(c); return; }

        if (*stream_fd >= 0) {
            printf("[HTTP] 新浏览器连上来了，断开旧的\n");
            close(*stream_fd);
        }
        *stream_fd = c;
        printf("[HTTP] 浏览器开始看视频\n");

    } else if (strncmp(req, "GET / ", 6) == 0) {
        // 网页本身
        char header[256];
        snprintf(header, sizeof(header),
                 "HTTP/1.0 200 OK\r\n"
                 "Content-Type: text/html; charset=utf-8\r\n"
                 "Content-Length: %zu\r\n"
                 "Connection: close\r\n"
                 "\r\n", strlen(INDEX_HTML));
        send_text(c, header);
        send_text(c, INDEX_HTML);
        close(c);

    } else {
        // 其他地址（比如浏览器自动要的 /favicon.ico）：回 404
        send_text(c, "HTTP/1.0 404 Not Found\r\nConnection: close\r\n\r\n");
        close(c);
    }
}

// 把一张 JPEG 发给浏览器。格式是：
//   --frame
//   Content-Type: image/jpeg
//   Content-Length: 图片大小
//   （空行）
//   图片数据
// 成功返回 true；失败（浏览器关了或太慢）返回 false
bool http_send_jpeg(int fd, const void* jpeg, size_t size) {
    char part_header[128];
    snprintf(part_header, sizeof(part_header),
             "--frame\r\n"
             "Content-Type: image/jpeg\r\n"
             "Content-Length: %zu\r\n"
             "\r\n", size);
    return send_text(fd, part_header)
        && send_all(fd, jpeg, size)
        && send_text(fd, "\r\n");
}

// =============================================================
// main
// =============================================================
int main(int argc, char** argv) {
    const char* device = (argc > 1) ? argv[1] : DEFAULT_DEVICE;

    // 【S1-2】按 Ctrl+C 时调用 on_sigint
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, nullptr);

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

    // 【S1-2】关掉"曝光优先"：光线暗时，摄像头为了画面亮会自动降到 15fps。
    // 关掉以后保持 30fps（画面可能暗一点）。有的驱动不支持，失败也不影响。
    struct v4l2_control ctrl;
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.id    = V4L2_CID_EXPOSURE_AUTO_PRIORITY;
    ctrl.value = 0;
    if (xioctl(fd, VIDIOC_S_CTRL, &ctrl) < 0) {
        perror("   关闭曝光优先失败（不影响运行）");
    } else {
        printf("   已关闭曝光优先，保持 30fps\n");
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
    int buf_count = req.count;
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
    }
    printf("④ %d 个缓冲区已映射\n", buf_count);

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
    printf("⑥ 开始采集\n");

    // =========================================================
    // 【S1-2】打开网络端口
    // =========================================================
    int listen_fd = http_listen(HTTP_PORT);
    if (listen_fd < 0) return 1;
    int stream_fd = -1;   // 正在看视频的浏览器，-1 表示没有
    printf("【HTTP】已打开端口 %d，在电脑浏览器打开 http://板子的IP:%d\n",
           HTTP_PORT, HTTP_PORT);
    printf("        （板子 IP 用 hostname -I 查），按 Ctrl+C 停止\n\n");

    // =========================================================
    // ⑦ 主循环：同时等两件事
    //    - 摄像头有新帧了       → 拿回来，发给浏览器，还回去
    //    - 有新的浏览器连上来了 → 接进来
    // =========================================================
    long long frame_id     = 0;
    long long sec_start_us = now_us();  // 这一秒从什么时候开始
    int       sec_frames   = 0;         // 这一秒拍了几帧
    int       sec_sent     = 0;         // 这一秒发给浏览器几帧

    while (g_running) {
        // poll 同时等两个 fd，谁先有事就先处理谁，最多等 2 秒
        struct pollfd pfds[2];
        pfds[0].fd = fd;         pfds[0].events = POLLIN;  // 摄像头
        pfds[1].fd = listen_fd;  pfds[1].events = POLLIN;  // 网络端口
        int pr = poll(pfds, 2, 2000);

        if (pr < 0) {
            if (errno == EINTR) continue;   // 被 Ctrl+C 打断，回到 while 检查 g_running
            perror("poll");
            break;
        }
        if (pr == 0) {
            printf("等了 2 秒没有新帧，摄像头可能有问题\n");
            continue;
        }

        // ---- 有新的浏览器连上来了 ----
        if (pfds[1].revents & POLLIN) {
            http_handle_new_connection(listen_fd, &stream_fd);
        }

        // ---- 摄像头出错了（比如被拔掉）----
        if (pfds[0].revents & (POLLERR | POLLHUP)) {
            printf("摄像头出错（被拔掉了？），退出。S1-5 会加自动重连\n");
            break;
        }

        // ---- 摄像头有新帧了 ----
        if (pfds[0].revents & POLLIN) {
            // 拿回一个装好图片的篮子
            struct v4l2_buffer buf;
            memset(&buf, 0, sizeof(buf));
            buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            buf.memory = V4L2_MEMORY_MMAP;
            if (xioctl(fd, VIDIOC_DQBUF, &buf) < 0) {
                perror("VIDIOC_DQBUF");
                break;
            }
            frame_id++;
            sec_frames++;

            // 【S1-2】有浏览器在看，就把这张 JPEG 发过去
            if (stream_fd >= 0) {
                if (http_send_jpeg(stream_fd, buf_addr[buf.index], buf.bytesused)) {
                    sec_sent++;
                } else {
                    printf("[HTTP] 浏览器断开了（关掉了页面，或者网络太慢）\n");
                    close(stream_fd);
                    stream_fd = -1;
                }
            }

            // 用完了，把篮子还给驱动
            if (xioctl(fd, VIDIOC_QBUF, &buf) < 0) {
                perror("VIDIOC_QBUF");
                break;
            }
        }

        // 【S1-2】每过 1 秒打印一次
        long long now = now_us();
        if (now - sec_start_us >= 1000000) {
            double secs = (now - sec_start_us) / 1000000.0;
            printf("帧 %lld | 采集 %.1f fps | 发送 %.1f fps | 浏览器：%s\n",
                   frame_id, sec_frames / secs, sec_sent / secs,
                   stream_fd >= 0 ? "已连接" : "未连接");
            sec_start_us = now;
            sec_frames   = 0;
            sec_sent     = 0;
        }
    }

    // =========================================================
    // ⑧ 停止、释放、关闭（和前面的顺序反过来）
    // =========================================================
    printf("\n正在停止...\n");
    if (stream_fd >= 0) close(stream_fd);
    close(listen_fd);
    xioctl(fd, VIDIOC_STREAMOFF, &type);
    for (int i = 0; i < buf_count; i++) {
        munmap(buf_addr[i], buf_len[i]);
    }
    close(fd);
    printf("⑧ 结束\n");
    return 0;
}
