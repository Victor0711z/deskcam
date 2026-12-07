// =============================================================
// S2 硬件版本 V2（纯 DMA-BUF 零拷贝，单线程）
//
// 数据链路（相比 V1 唯一区别：解码 → 编码只传 dma_fd，0 字节拷贝）：
//   V4L2Capture (MJPEG)
//     ──► MppDecoder (RK3588 MPP 硬解 → 导出 dma_fd + holder 托管归还)
//     ──► MppEncoder (导入同一个 dma_fd → RK3588 MPP H.264 硬编)
//     ──► RtspPusher (libavformat → RTSP → mediamtx → 浏览器 WebRTC)
//
// 编译（在 s2_hardware/v2_zerocopy 目录下）：
//   cmake -B build && cmake --build build
//
// 运行：
//   ./build/cam_s2_v2
//   ./build/cam_s2_v2 --csv ../../results/s2/v2/20261206/stats.csv
// =============================================================

#include "codec_interfaces.h"
#include "frame.h"
#include "rk/mpp_decoder.h"
#include "rk/mpp_encoder.h"
#include "rtsp_pusher.h"
#include "stats_logger.h"
#include "v4l2_capture.h"

#include <poll.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>

namespace {

volatile sig_atomic_t g_running = 1;
void on_sigint(int) { g_running = 0; }

int64_t now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

void print_usage(const char* prog) {
    printf("用法：%s [选项]\n", prog);
    printf("选项：\n");
    printf("  --device <路径>    摄像头设备路径（默认 C270 by-id 路径）\n");
    printf("  --rtsp <URL>       RTSP 推流地址（默认 rtsp://127.0.0.1:8554/deskcam）\n");
    printf("  --bitrate <kbps>   编码码率（默认 4000）\n");
    printf("  --gop <帧数>       关键帧间隔 GOP（默认 30）\n");
    printf("  --csv <文件>       每秒统计输出到 CSV 文件\n");
    printf("  --duration <秒>    定时运行 N 秒后自动退出（0=一直运行，默认 0）\n");
    printf("  -h, --help         打印帮助\n");
}

}  // namespace

int main(int argc, char** argv) {
    CaptureConfig cap_cfg;
    EncoderConfig enc_cfg;
    RtspConfig    rtsp_cfg;
    std::string   csv_path;
    int           duration_s = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) {
            cap_cfg.device = argv[++i];
        } else if (strcmp(argv[i], "--rtsp") == 0 && i + 1 < argc) {
            rtsp_cfg.url = argv[++i];
        } else if (strcmp(argv[i], "--bitrate") == 0 && i + 1 < argc) {
            enc_cfg.bitrate_kbps = std::atoi(argv[++i]);
        } else if (strcmp(argv[i], "--gop") == 0 && i + 1 < argc) {
            enc_cfg.gop = std::atoi(argv[++i]);
        } else if (strcmp(argv[i], "--csv") == 0 && i + 1 < argc) {
            csv_path = argv[++i];
        } else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            duration_s = std::atoi(argv[++i]);
        } else {
            printf("未知参数或缺少值：%s\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    StatsLogger stats;
    if (!csv_path.empty() && !stats.open(csv_path)) {
        return 1;
    }

    V4L2Capture cam;
    if (!cam.open(cap_cfg)) {
        return 1;
    }

    enc_cfg.width   = cam.width();
    enc_cfg.height  = cam.height();
    enc_cfg.fps     = cap_cfg.fps;
    rtsp_cfg.width  = cam.width();
    rtsp_cfg.height = cam.height();
    rtsp_cfg.fps    = cap_cfg.fps;

    std::unique_ptr<IDecoder> decoder = std::make_unique<MppDecoder>();
    std::unique_ptr<IEncoder> encoder = std::make_unique<MppEncoder>();
    if (!decoder->init(cam.width(), cam.height())) {
        return 1;
    }
    if (!encoder->init(enc_cfg)) {
        return 1;
    }

    RtspPusher pusher;
    if (!pusher.open(rtsp_cfg, encoder->extradata())) {
        return 1;
    }

    printf("\n【S2 硬件版 V2（零拷贝）】启动成功：解码=%s | 编码=%s | 推流=%s\n",
           decoder->name(), encoder->name(), rtsp_cfg.url.c_str());
    printf("浏览器打开 WebRTC 页面：http://<板子IP>:8889/deskcam （按 Ctrl+C 停止）\n\n");

    const int64_t start_us = now_us();
    int64_t  sec_start_us  = start_us;
    int64_t  last_frame_us = 0;
    uint64_t last_frame_id = 0;

    int    sec_frames     = 0;
    double sec_max_dt_ms  = 0.0;
    double sec_dec_sum_ms = 0.0;
    double sec_enc_sum_ms = 0.0;
    double sec_psh_sum_ms = 0.0;

    while (g_running) {
        if (duration_s > 0 && (now_us() - start_us) >= static_cast<int64_t>(duration_s) * 1000000) {
            printf("[Main] 已达到定时 %d 秒，准备退出...\n", duration_s);
            break;
        }

        struct pollfd pfd;
        pfd.fd     = cam.fd();
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, 1000);
        if (pr < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            break;
        }
        if (pr == 0) {
            printf("[Main] 等待摄像头帧超时（1s）\n");
            continue;
        }

        // ① 采一帧 MJPEG
        Frame mjpeg;
        if (!cam.acquire_frame(mjpeg)) {
            break;
        }

        // ② MPP 硬解（只导出 dma_fd，0 拷贝）
        int64_t t0 = now_us();
        auto raw_opt = decoder->decode(mjpeg);
        int64_t t1 = now_us();

        // 立刻归还 V4L2 缓冲区
        cam.release_frame(mjpeg);

        // ③ MPP 硬编（导入同一个 dma_fd，0 拷贝）+ RTSP 推流
        double dec_ms  = (t1 - t0) / 1000.0;
        double enc_ms  = 0.0;
        double push_ms = 0.0;

        if (raw_opt.has_value()) {
            int64_t t2 = now_us();
            auto packets = encoder->encode(*raw_opt);
            int64_t t3 = now_us();
            enc_ms = (t3 - t2) / 1000.0;

            // 编码完成，立刻释放 raw_opt 触发 Frame::holder 把显存还回解码缓冲池
            raw_opt.reset();

            int64_t t4 = now_us();
            for (const auto& pkt : packets) {
                pusher.push(pkt);
            }
            int64_t t5 = now_us();
            push_ms = (t5 - t4) / 1000.0;

            stats.record_frame_timings(dec_ms, enc_ms, push_ms);
        }

        // ④ 每秒统计与落盘
        last_frame_id = mjpeg.frame_id;
        sec_frames++;
        if (last_frame_us > 0) {
            double dt_ms = (mjpeg.ts_us - last_frame_us) / 1000.0;
            if (dt_ms > sec_max_dt_ms) sec_max_dt_ms = dt_ms;
        }
        last_frame_us   = mjpeg.ts_us;
        sec_dec_sum_ms += dec_ms;
        sec_enc_sum_ms += enc_ms;
        sec_psh_sum_ms += push_ms;

        int64_t now = now_us();
        if (now - sec_start_us >= 1000000) {
            double secs = (now - sec_start_us) / 1000000.0;
            SecondStats s;
            s.elapsed_s       = (now - start_us) / 1000000.0;
            s.frame_id        = last_frame_id;
            s.fps             = sec_frames / secs;
            s.max_interval_ms = sec_max_dt_ms;
            s.dec_avg_ms      = sec_frames > 0 ? (sec_dec_sum_ms / sec_frames) : 0.0;
            s.enc_avg_ms      = sec_frames > 0 ? (sec_enc_sum_ms / sec_frames) : 0.0;
            s.push_avg_ms     = sec_frames > 0 ? (sec_psh_sum_ms / sec_frames) : 0.0;
            s.rss_mb          = StatsLogger::current_rss_mb();

            printf("帧 %llu | %.1f fps | 最大间隔 %.1f ms | 解码 %.2f ms | 编码 %.2f ms | 推流 %.2f ms | RSS %.1f MB\n",
                   static_cast<unsigned long long>(s.frame_id),
                   s.fps, s.max_interval_ms,
                   s.dec_avg_ms, s.enc_avg_ms, s.push_avg_ms, s.rss_mb);

            if (stats.is_open()) {
                stats.write_row(s);
            }

            sec_start_us   = now;
            sec_frames     = 0;
            sec_max_dt_ms  = 0.0;
            sec_dec_sum_ms = 0.0;
            sec_enc_sum_ms = 0.0;
            sec_psh_sum_ms = 0.0;
        }
    }

    printf("\n正在停止...\n");
    stats.print_summary();
    pusher.close();
    encoder->close();
    decoder->close();
    cam.close();
    stats.close();
    return 0;
}
