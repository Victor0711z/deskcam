// =============================================================
// S1 视频采集与显示（当前进度：S1-3，拆模块 + struct Frame + CMake）
//
// 编译（在 s1_capture 目录下执行）：
//   cmake -B build          # 第 1 次生成编译规则
//   cmake --build build     # 编译生成 build/cam
//
// 运行：
//   ./build/cam             # 默认使用 C270 的 by-id 路径
//   ./build/cam /dev/video1 # 也可以手动指定设备
//
// 查看：电脑浏览器打开 http://板子的IP:8080 （按 Ctrl+C 停止）
//
// 文件分工（看 #include 就知道 main.cpp 把谁串在了一起）：
//   frame.h          一帧画面的“标准包装箱”（struct Frame）
//   v4l2_capture.*   只管摄像头采集
//   http_mjpeg.*     只管网页与 MJPEG 推流
//   main.cpp         总控台：左手从 cam 拿 Frame，右手交给 http 发出去
// =============================================================

#include "frame.h"
#include "v4l2_capture.h"
#include "http_mjpeg.h"

#include <poll.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

const int HTTP_PORT       = 8080;
const int SEND_TIMEOUT_MS = 100;

volatile sig_atomic_t g_running = 1;
void on_sigint(int) { g_running = 0; }

int64_t now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

}  // namespace

int main(int argc, char** argv) {
    // 按 Ctrl+C 时把 g_running 改成 0，让主循环优雅退出
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, nullptr);

    // 1. 打开摄像头
    CaptureConfig cfg;
    if (argc > 1) {
        cfg.device = argv[1];
    }
    V4L2Capture cam;
    if (!cam.open(cfg)) {
        return 1;
    }

    // 2. 打开 HTTP 端口（失败退出时，cam 的析构函数会自动清理摄像头资源）
    HttpMjpegServer http;
    if (!http.listen(HTTP_PORT, SEND_TIMEOUT_MS)) {
        return 1;
    }
    printf("【HTTP】已打开端口 %d，在电脑浏览器打开 http://板子的IP:%d\n",
           HTTP_PORT, HTTP_PORT);
    printf("        （板子 IP 用 hostname -I 查），按 Ctrl+C 停止\n\n");

    // 3. 主循环（单线程）：poll 同时等摄像头新帧 + 浏览器新连接
    int64_t  sec_start_us   = now_us();
    int64_t  last_frame_us  = 0;
    int      sec_frames     = 0;
    int      sec_sent       = 0;
    double   sec_max_dt_ms  = 0.0;
    uint64_t last_frame_id  = 0;

    while (g_running) {
        struct pollfd pfds[2];
        pfds[0].fd = cam.fd();         pfds[0].events = POLLIN;
        pfds[1].fd = http.listen_fd(); pfds[1].events = POLLIN;
        int pr = poll(pfds, 2, 2000);

        if (pr < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            break;
        }
        if (pr == 0) {
            printf("等了 2 秒没有新帧，摄像头可能有问题\n");
            continue;
        }

        // 有新浏览器连上来
        if (pfds[1].revents & POLLIN) {
            http.handle_new_connection();
        }

        // 摄像头出错（比如被拔掉）
        if (pfds[0].revents & (POLLERR | POLLHUP)) {
            printf("摄像头出错（被拔掉了？），退出。S1-4 会加自动重连\n");
            break;
        }

        // 摄像头有新帧了：左手拿帧 → 右手发送 → 还回缓冲区
        if (pfds[0].revents & POLLIN) {
            Frame frame;
            if (!cam.acquire_frame(frame)) {
                break;
            }
            last_frame_id = frame.frame_id;
            sec_frames++;

            // 用 Frame 里的采集时间戳计算相邻两帧的间隔（ms）
            if (last_frame_us > 0) {
                double dt_ms = (frame.ts_us - last_frame_us) / 1000.0;
                if (dt_ms > sec_max_dt_ms) sec_max_dt_ms = dt_ms;
            }
            last_frame_us = frame.ts_us;

            if (http.has_client() && http.send_frame(frame)) {
                sec_sent++;
            }

            if (!cam.release_frame(frame)) {
                break;
            }
        }

        // 每过 1 秒打印一次统计
        int64_t now = now_us();
        if (now - sec_start_us >= 1000000) {
            double secs = (now - sec_start_us) / 1000000.0;
            printf("帧 %llu | 采集 %.1f fps | 发送 %.1f fps | 最大帧间隔 %.1f ms | 浏览器：%s\n",
                   static_cast<unsigned long long>(last_frame_id),
                   sec_frames / secs,
                   sec_sent / secs,
                   sec_max_dt_ms,
                   http.has_client() ? "已连接" : "未连接");
            sec_start_us  = now;
            sec_frames    = 0;
            sec_sent      = 0;
            sec_max_dt_ms = 0.0;
        }
    }

    // 4. 优雅停止释放
    printf("\n正在停止...\n");
    http.close();
    cam.close();
    printf("⑧ 结束\n");
    return 0;
}
