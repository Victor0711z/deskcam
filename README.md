# deskcam — RK3588 离线 AI 桌面摄像头

基于 **Orange Pi 5 Plus（RK3588）** 与 **罗技 C270** 的全离线端侧 AI 桌面摄像头项目：纯软件实现**人脸跟随与智能裁剪（数字跟随，无云台）**，目标在 720p 输入下全流程稳定 **30 FPS**，并为后续本地语音 / 多模态 LLM 服务预留接口与资源预算。

> 完整需求见 [PRD](docs/RK3588_端侧AI桌面摄像头_PRD.docx)，各阶段视频链路与延迟对比见 [各阶段环节梳理](docs/各阶段环节梳理.md)。

## 硬件与基础环境

| 项 | 配置 |
|---|---|
| 主板 | Orange Pi 5 Plus（RK3588，8 GB，NPU 3 核） |
| 系统与驱动 | Orange Pi Ubuntu 22.04（BSP 内核 6.1.99），MPP 1.5.0、RGA 2.2.0、RKNPU v0.9.8 |
| 摄像头 | 罗技 C270（USB 2.0 UVC，720p@30fps MJPEG） |
| 视觉资源上限 | NPU ≤ 1 核、内存 ≤ 500 MB、CPU ≤ 1.5 大核（其余预留给后续语音与 LLM） |

## 开发路线与进度

| 阶段 | 目录 | 核心内容 | 状态 |
|---|---|---|---|
| **S0** | `s0_env/` | 环境搭建与硬件验证 | 🟡 基本完成（待整理 `docs/env.md`） |
| **S1** | `s1_capture/` | V4L2 mmap 采集 + HTTP MJPEG 实时显示 + 模块化/CMake + 热拔插重连 + CSV（实测端到端延迟 **0.27 s**） | ✅ 已完成（`s1-1` ~ `s1-4`） |
| **S2** | `s2_codec/` | **软件 Baseline（V0）**：`libjpeg-turbo` + `x264`；**硬件优化（V1–V3）**：MPP 硬编硬解 + DMA-BUF 零拷贝 + 多线程 → RTSP/`mediamtx`/WebRTC | ⬜ 下一步 |
| **S3** | `s3_crop/` | 裁剪与缩放（手动虚拟镜头：CPU 基线 vs RGA 硬件） | ⬜ 未开始 |
| **S4** | `s4_detect/` | 人脸检测（CPU YuNet 基线 → RKNN INT8 RetinaFace） | ⬜ 未开始 |
| **S5** | `s5_track/` | 多目标跟踪（SORT）与主目标选择 | ⬜ 未开始 |
| **S6** | `s6_follow/` | 数字跟随（主目标自动驱动虚拟镜头与平滑构图） | ⬜ 未开始 |
| **S7** | `s7_service/` | 5 线程流水线优化、`vision_service` 服务化、IPC 接口与语音/LLM mock | ⬜ 未开始 |
| **S8** | `s8_advanced/` | 进阶扩展（v4l2loopback、UVC Gadget、多人构图等，可选） | ⬜ 未开始 |

## 目录结构

```text
deskcam/
├── README.md          # 项目总览
├── .gitignore         # 忽略 build/、可执行文件及大体积音视频产物
├── docs/              # PRD、各阶段环节梳理.md、后续 env.md 与 perf_report.md
├── results/           # 各阶段实测数据（CSV、日志）
├── s0_env/            # S0 环境检查记录
└── s1_capture/        # S1 视频采集与显示（CMake 多文件工程）
    ├── CMakeLists.txt
    ├── frame.h
    ├── v4l2_capture.h / .cpp
    ├── http_mjpeg.h / .cpp
    ├── csv_logger.h / .cpp
    └── main.cpp
```

## 快速运行（S1）

```bash
cd s1_capture
cmake -B build && cmake --build build
./build/cam --csv ../results/s1/s1-4/stats.csv
```

浏览器打开 `http://<板子IP>:8080` 查看实时画面，按 `Ctrl+C` 退出。详细说明见 [s1_capture/README.md](s1_capture/README.md)。

## 仓库管理约定

- **按阶段建目录**：做到哪个阶段再建对应文件夹（`s1_capture/`、`s2_codec/` ……）。
- **用 Git 标签记录里程碑**：阶段内的小步骤或对照版本在同目录演进，完成后打标签（如 `s1-1` ~ `s1-4`、`s2-v0` ~ `s2-v3`），随时可用 `git tag` / `git checkout <tag>` 回看历史版本。
- **实验数据落盘**：统一按 `results/<阶段>/<步骤或版本>/<日期>/` 存放，见 [results/README.md](results/README.md)。
