# S2 软件版本（Baseline / V0）

目标：跑通**纯 CPU 软解码 + 软编码 + RTSP 推流**完整链路，作为后续硬件版本（`s2_hardware/`）的性能对比基线（V0）。

## 数据链路

```text
C270 (MJPEG) ──► V4L2Capture ──► CpuDecoder (libjpeg-turbo → I420)
                             ──► X264Encoder (x264 ultrafast+zerolatency → H.264)
                             ──► RtspPusher (libavformat → RTSP → mediamtx → 浏览器 WebRTC)
```

## 文件分工（复用 vs 新增）

```text
s2_software/
├── CMakeLists.txt           # 编译说明书（链接 libturbojpeg / x264 / libavformat）
├── frame.h                  # [升级复用] Frame（新增 I420/stride/holder）+ EncodedPacket
├── v4l2_capture.h / .cpp    # [直接复用] S1 的 V4L2 mmap 采集模块
├── codec_interfaces.h       # [新增] IDecoder / IEncoder 抽象接口与统一编码参数
├── cpu_decoder.h / .cpp     # [新增] libjpeg-turbo 软解（MJPEG → I420）
├── x264_encoder.h / .cpp    # [新增] libx264 软编（I420 → H.264，4 Mbps/GOP 30/CBR）
├── rtsp_pusher.h / .cpp     # [新增] libavformat 推 RTSP 到本地 mediamtx
├── stats_logger.h / .cpp    # [升级复用] 统一计时（p50/p99）+ RSS 内存 + CSV 落盘
└── main.cpp                 # [升级复用] 命令行参数解析与单线程主循环
```

## 编译与运行

```bash
# 1. 先在另一个终端启动 mediamtx
cd ~/mediamtx && ./mediamtx

# 2. 编译并运行 S2 软件版
cd ~/Desktop/deskcam/s2_software
cmake -B build && cmake --build build
./build/cam_s2_sw --csv ../results/s2/v0/stats.csv
```

浏览器打开 `http://<板子IP>:8889/deskcam` 观看 WebRTC 实时画面，按 `Ctrl+C` 停止。
