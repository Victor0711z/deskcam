// =============================================================
// S1 视频采集与显示（当前进度：S1-4，热拔插自动重连 + CSV 统计记录）
//
// 编译（在 s1_capture 目录下执行）：
//   cmake -B build
//   cmake --build build
//
// 运行：
//   ./build/cam                                   # 默认设备，仅终端打印
//   ./build/cam --csv ../results/s1/stats.csv     # 同时每秒记录 CSV
//   ./build/cam /dev/video0 --csv stats.csv       # 指定设备 + 记录 CSV
//
// 查看：电脑浏览器打开 http://板子的IP:8080 （按 Ctrl+C 停止）
//
// 文件分工：
//   frame.h          一帧画面的“标准包装箱”（struct Frame）
//   v4l2_capture.*   摄像头管家（V4L2 打开、拿帧、还帧、关闭）
//   http_mjpeg.*     网页管家（8080 端口、HTML、MJPEG 视频流）
//   csv_logger.*     CSV 管家（每秒统计数据落盘）
//   main.cpp         总控台（poll 调度 + 摄像头拔插重连状态机）
// =============================================================

#include "frame.h"
#include "v4l2_capture.h"
#include "http_mjpeg.h"
#include "csv_logger.h"

#include <poll.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

namespace {

const int     HTTP_PORT            = 8080;
const int     SEND_TIMEOUT_MS      = 100;
const int     MAX_TIMEOUT_COUNT    = 3;       // 连续 3 秒没收到帧则判定摄像头假死并重连
const int64_t UDEV_SETTLE_US       = 300000;  // 检测到设备插入后等 300ms 让驱动就绪
const int64_t RETRY_INTERVAL_US    = 1000000; // 重连失败时最多每秒重试一次

volatile sig_atomic_t g_running = 1;
void on_sigint(int) { g_running = 0; }

int64_t now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

void print_usage(const char* prog) {
    printf("用法：%s [设备路径] [--csv 输出文件.csv]\n", prog);
    printf("示例：\n");
    printf("  %s\n", prog);
    printf("  %s --csv ../results/s1/s1-4/stats.csv\n", prog);
    printf("  %s /dev/video0 --csv stats.csv\n", prog);
}

}  // namespace

int main(int argc, char** argv) {
    // 解析命令行参数：支持可选设备路径和 --csv <路径>
    CaptureConfig cfg;
    std::string csv_path;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--csv") == 0) {
            if (i + 1 >= argc) {
                printf("错误：--csv 后面需要跟文件路径\n");
                return 1;
            }
            csv_path = argv[++i];
        } else {
            cfg.device = argv[i];
        }
    }

    // 注册 Ctrl+C 信号处理，让主循环优雅退出
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, nullptr);

    // 1. 如果指定了 --csv，先打开 CSV 文件
    CsvLogger csv;
    if (!csv_path.empty() && !csv.open(csv_path)) {
        return 1;
    }

    // 2. 先开 HTTP 端口：这样即使摄像头拔掉或启动时没插，网页服务也一直在线
    HttpMjpegServer http;
    if (!http.listen(HTTP_PORT, SEND_TIMEOUT_MS)) {
        return 1;
    }
    printf("【HTTP】已打开端口 %d，在电脑浏览器打开 http://板子的IP:%d\n",
           HTTP_PORT, HTTP_PORT);
    printf("        （板子 IP 用 hostname -I 查），按 Ctrl+C 停止\n\n");

    // 3. 尝试打开摄像头（没插也没关系，主循环会自动等它插上再连）
    V4L2Capture cam;
    if (!cam.open(cfg)) {
        printf("[CAM] 暂时未连上摄像头，程序继续运行，等待摄像头插入后自动重连...\n\n");
    }

    // 4. 主循环（单线程，双状态机：cam.is_open() 为 true=正常采集，false=等待重连）
    const int64_t program_start_us = now_us();
    int64_t  sec_start_us   = program_start_us;
    int64_t  last_frame_us  = 0;
    int64_t  device_seen_us = 0;
    int64_t  last_retry_us  = program_start_us;
    int      timeout_count  = 0;
    int      sec_frames     = 0;
    int      sec_sent       = 0;
    double   sec_max_dt_ms  = 0.0;
    uint64_t last_frame_id  = 0;

    while (g_running) {
        if (cam.is_open()) {
            // ================= 状态 A：正常采集中 =================
            struct pollfd pfds[2];
            pfds[0].fd = cam.fd();         pfds[0].events = POLLIN;
            pfds[1].fd = http.listen_fd(); pfds[1].events = POLLIN;
            int pr = poll(pfds, 2, 1000);

            if (pr < 0) {
                if (errno == EINTR) continue;
                perror("poll");
                break;
            }

            if (pr == 0) {
                timeout_count++;
                if (timeout_count >= MAX_TIMEOUT_COUNT) {
                    printf("[CAM] 连续 %d 秒没有新帧，断开并尝试自动重连...\n",
                           MAX_TIMEOUT_COUNT);
                    cam.close();
                    last_frame_us  = 0;
                    timeout_count  = 0;
                    device_seen_us = 0;
                    last_retry_us  = now_us();
                }
            } else {
                // 有新浏览器连上来
                if (pfds[1].revents & POLLIN) {
                    http.handle_new_connection();
                }

                // 摄像头断开（拔掉 USB 会触发 POLLERR 或 POLLHUP）
                if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    printf("[CAM] 摄像头已断开（被拔掉了？），释放资源并等待自动重连...\n");
                    cam.close();
                    last_frame_us  = 0;
                    timeout_count  = 0;
                    device_seen_us = 0;
                    last_retry_us  = now_us();
                } else if (pfds[0].revents & POLLIN) {
                    // 摄像头有新帧：左手拿帧 → 右手发送 → 还回缓冲区
                    timeout_count = 0;
                    Frame frame;
                    if (!cam.acquire_frame(frame)) {
                        printf("[CAM] 采帧失败，释放资源并等待自动重连...\n");
                        cam.close();
                        last_frame_us  = 0;
                        device_seen_us = 0;
                        last_retry_us  = now_us();
                    } else {
                        last_frame_id = frame.frame_id;
                        sec_frames++;

                        if (last_frame_us > 0) {
                            double dt_ms = (frame.ts_us - last_frame_us) / 1000.0;
                            if (dt_ms > sec_max_dt_ms) sec_max_dt_ms = dt_ms;
                        }
                        last_frame_us = frame.ts_us;

                        if (http.has_client() && http.send_frame(frame)) {
                            sec_sent++;
                        }

                        if (!cam.release_frame(frame)) {
                            printf("[CAM] 归还缓冲区失败，释放资源并等待自动重连...\n");
                            cam.close();
                            last_frame_us  = 0;
                            device_seen_us = 0;
                            last_retry_us  = now_us();
                        }
                    }
                }
            }
        } else {
            // ================= 状态 B：等待摄像头重连 =================
            // 只监听 HTTP 端口（超时 200ms）：既保持网页活着，又不空转烧 CPU
            struct pollfd pfd;
            pfd.fd     = http.listen_fd();
            pfd.events = POLLIN;
            int pr = poll(&pfd, 1, 200);

            if (pr < 0) {
                if (errno == EINTR) continue;
                perror("poll");
                break;
            }
            if (pr > 0 && (pfd.revents & POLLIN)) {
                http.handle_new_connection();
            }

            // 检查设备路径是否已重新出现且可读写
            int64_t now = now_us();
            if (access(cfg.device.c_str(), R_OK | W_OK) == 0) {
                if (device_seen_us == 0) {
                    device_seen_us = now;
                    printf("[CAM] 检测到摄像头插入，等待驱动就绪后重连...\n");
                } else if (now - device_seen_us >= UDEV_SETTLE_US &&
                           now - last_retry_us  >= RETRY_INTERVAL_US) {
                    last_retry_us = now;
                    if (cam.open(cfg)) {
                        printf("[CAM] 摄像头重连成功，恢复采集！\n");
                        device_seen_us = 0;
                        last_frame_us  = 0;
                        timeout_count  = 0;
                    }
                }
            } else {
                device_seen_us = 0;
            }
        }

        // 每过 1 秒：终端打印 + 写一行 CSV
        int64_t now = now_us();
        if (now - sec_start_us >= 1000000) {
            double secs      = (now - sec_start_us) / 1000000.0;
            double cap_fps   = sec_frames / secs;
            double send_fps  = sec_sent / secs;
            double elapsed_s = (now - program_start_us) / 1000000.0;

            printf("帧 %llu | 采集 %.1f fps | 发送 %.1f fps | 最大帧间隔 %.1f ms | 摄像头：%s | 浏览器：%s\n",
                   static_cast<unsigned long long>(last_frame_id),
                   cap_fps,
                   send_fps,
                   sec_max_dt_ms,
                   cam.is_open() ? "在线" : "重连中",
                   http.has_client() ? "已连接" : "未连接");

            if (csv.is_open()) {
                csv.write_row(elapsed_s, last_frame_id, cap_fps, send_fps,
                              sec_max_dt_ms, cam.is_open(), http.has_client());
            }

            sec_start_us  = now;
            sec_frames    = 0;
            sec_sent      = 0;
            sec_max_dt_ms = 0.0;
        }
    }

    // 5. 优雅停止释放
    printf("\n正在停止...\n");
    csv.close();
    http.close();
    cam.close();
    printf("⑧ 结束\n");
    return 0;
}
