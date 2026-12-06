# S2 交接文档（给新对话的 AI 快速接手用）

> **当前节点**：S1 已全部完成并推送至 GitHub（`main` / `tag: s1-4`，commit `e6cf673`）。下一步正式开启 **S2（视频编解码与推流）**。

---

## 1. 协作风格与用户背景（请务必遵守）

- 用户正在从零学习音视频工程与 C++（在 S1 刚刚入门 `.h/.cpp` 拆分、链接器、`struct`/`class` 和 `CMake`）。
- **严格按 PRD 分阶段推进，不要把后面阶段的概念提前揉进当前步骤**。
- 引入新库、新概念（如 `libjpeg-turbo`、`x264`、`MPP`、`DMA-BUF`、`libavformat`、`RTSP/WebRTC`）前，先用通俗直观的类比讲清**为什么需要它、数据怎么流**，再写代码。
- 代码保持小步迭代、注释通俗易懂；每完成一个小里程碑（如 `s2-v0`）先实机编译验证，再按用户确认的命名 `commit` + 打 `tag` + `push`。

---

## 2. 硬件与开发环境现状

- **主板与系统**：Orange Pi 5 Plus（RK3588, 8 GB），Orange Pi 官方 Ubuntu 22.04（BSP 内核 `6.1.99-rockchip-rk3588`），局域网 IP `192.168.1.100`。
- **底层驱动/库**：MPP 1.5.0、RGA 2.2.0、RKNPU v0.9.8；`g++ 11.4.0`、`GNU Make 4.3`、`cmake` 均已安装可用；`~/mediamtx` 已安装。
- **摄像头**：罗技 C270（USB 2.0 UVC），默认使用稳定路径：
  `/dev/v4l/by-id/usb-046d_C270_HD_WEBCAM_200901010001-video-index0`（720p@30fps 只能用 MJPEG）。
- **环境小坑提示**：
  - 系统里旧的阿里云 Docker apt 源缺 GPG 公钥，执行 `sudo apt update` 会返回非 0 退出码；用 `apt install` 装包时不要被 `apt update && ...` 阻断，或直接 `sudo apt install -y <pkg>`。
  - `sudo` 需要用户输入密码，需要 root 安装依赖时请给出明确命令由用户在终端执行。

---

## 3. S1 已完成成果与重要决策变更

1. **已完成范围（`s1_capture/`，标签 `s1-1` ~ `s1-4`）**：
   - C++ 手写 V4L2 mmap 采集（1280×720@30fps MJPEG，已关闭 `V4L2_CID_EXPOSURE_AUTO_PRIORITY` 防暗光降帧）。
   - 单线程 `poll()` + 自写 HTTP 8080 端口 `multipart/x-mixed-replace` MJPEG 实时播放。
   - 已拆分为模块化 CMake 工程：`frame.h`、`v4l2_capture.h/.cpp`、`http_mjpeg.h/.cpp`、`csv_logger.h/.cpp`、`main.cpp`、`CMakeLists.txt`。
   - 已实现摄像头冷启动/热拔插自动重连状态机，以及 `--csv` 每秒统计落盘（实测样例见 `results/s1/s1-4/20261205/stats.csv`）。
   - **S1 实测结果**：采集/发送稳定 **30.0 fps**，最大帧间隔 ~36 ms，**端到端延迟实测 0.27 秒**（已记录于 `docs/各阶段环节梳理.md`）。
2. **重要范围变更（已同步更新 PRD 与文档）**：
   - 原 PRD 中 S1 的 `libjpeg-turbo` CPU 软解码测速已移除，**编解码与纯 CPU Baseline 统一归入 S2**，不再拆成两半。

---

## 4. S2 任务规划与已有参考资料

### 目录与版本管理
- 新建 `s2_codec/` 目录（可复用 `s1_capture/` 中的 `frame.h`、`v4l2_capture.*`、`csv_logger.*`）。
- 同一份代码通过配置/开关切换 V0–V3，每个版本完成后打标签（`s2-v0` ~ `s2-v3`），实测数据放 `results/s2/`。

### S2 分为清晰的两大部分
1. **S2-软件（Baseline / `V0`）**：
   - 链路：`V4L2Capture` → `libjpeg-turbo` CPU 软解码（顺便用 `tjDecompressHeader3` 确认 C270 MJPEG 是 4:2:2 还是 4:2:0）→ `x264` CPU 软编码（`ultrafast + zerolatency`，统一参数：4 Mbps、GOP 30、无 B 帧、CBR）→ `libavformat` 推 RTSP → `mediamtx` → 浏览器 WebRTC。
   - 目标：跑通软件全链路，测出 **V0 Baseline** 的帧率、解码/编码 p50、端到端延迟、CPU 占用、RSS 内存。
2. **S2-硬件（优化 / `V1` → `V2` → `V3`）**：
   - **V1**：编解码换成 RK3588 **MPP C API**（帧数据先走普通内存拷贝）→ 量化硬件编解码收益。
   - **V2**：解码输出的 **DMA-BUF fd** 直接导入 MPP 编码器（去拷贝）→ 量化零拷贝收益。
   - **V3**：采集 / 解码 / 编码推流分线程 + 有界队列（满则丢最旧）→ 量化多线程对延迟与稳定性的收益；完成 30 分钟长稳测试。

### 已有参考资产（在旁边的 `~/Desktop/video/` 目录）
- `~/Desktop/video/docs/S2视频链路_技术选型与对照实验设计.docx`：完整的 V0–V3 架构要求、测量条件与简历数据表模板。
- `~/Desktop/video/apps/s2_ref_gstreamer.py` & `~/Desktop/video/docs/perf_records.csv`：GStreamer 硬件参考线已跑过 3 轮（解码 p50 约 1.43–1.62 ms、编码 p50 约 2.09–2.13 ms、板内总延迟 p50 约 4.29–4.56 ms、CPU 增量约 0.44–0.54 核；注意 CSV 中记录的 `60.0 fps` 疑似 tracer 双计数，最终写入 `perf_report.md` 前需核对）。

---

## 5. 新对话开局建议阅读的文件

1. `README.md` — 项目总览与当前进度
2. `docs/各阶段环节梳理.md` — 各阶段视频链路与端到端延迟汇总表（S2 测完后需回填延迟）
3. `docs/RK3588_端侧AI桌面摄像头_PRD.docx` — 第 5 节（S2）、第 7 节（接口）、第 9 节（配置）、第 10 节（验收）
4. `~/Desktop/video/docs/S2视频链路_技术选型与对照实验设计.docx` — S2 实验设计与 V0–V3 指标定义
5. `s1_capture/` — S1 现有代码结构（可直接复用 `frame.h`、`v4l2_capture.*`、`csv_logger.*`）
