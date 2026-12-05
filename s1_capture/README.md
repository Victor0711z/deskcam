# S1 视频采集与显示

目标：浏览器里稳定看到 C270 的实时画面，搭好基础代码结构，并做到拔插不崩溃、记录帧率统计。

## 文件分工（S1-4 完整结构）

```
s1_capture/
├── CMakeLists.txt       # 编译说明书（把 4 个 .cpp 拼成 build/cam）
├── frame.h              # 一帧画面的“标准包装箱”（struct Frame，纯数据结构）
├── v4l2_capture.h/.cpp  # 摄像头管家：V4L2 打开、设格式、mmap、拿帧、还帧、关闭
├── http_mjpeg.h/.cpp    # 网页管家：开 8080 端口、发 HTML、推 MJPEG 视频流
├── csv_logger.h/.cpp    # CSV 管家：把每秒帧率/最大帧间隔/状态写入 CSV
└── main.cpp             # 总控台：poll 调度 + 摄像头热拔插自动重连状态机
```

## 编译和运行

```bash
cd ~/Desktop/deskcam/s1_capture
cmake -B build                                              # 生成编译规则
cmake --build build                                         # 编译生成 build/cam
./build/cam                                                 # 运行（仅终端打印）
./build/cam --csv ../results/s1/s1-4/20261205/stats.csv     # 同时记录 CSV
./build/cam /dev/videoX --csv stats.csv                     # 指定设备 + 记录 CSV
```

## 步骤（都在这个文件夹里改，用 Git 标签区分）

| 步骤 | Git 标签 | 做什么 | 新学的东西 | 状态 |
|---|---|---|---|---|
| 1 | `s1-1` | 拿 N 帧，存成 jpg | V4L2、ioctl、mmap | ✅ 已跑通 |
| 2 | `s1-2` | 浏览器看实时画面（单线程） | socket、HTTP | ✅ 已完成 |
| 3 | `s1-3` | 拆成几个文件、加 struct Frame | 分文件、CMake | ✅ 已完成 |
| 4 | `s1-4` | 拔插恢复、写 CSV | 状态机、错误处理、文件 IO | ✅ 已完成 |

第 1–2 步把功能做出来，第 3 步整理代码，第 4 步做稳定。S1 全程单线程，不涉及编解码（CPU 软解与硬件编解码统一放到 S2）。

## 常见问题（帧率不够 30 fps 时）

如果帧间隔是 40–67 ms，可能是光线太暗，摄像头自动降了帧率（代码里已经尝试关闭曝光优先，也可手动确认）：

```bash
v4l2-ctl -d /dev/videoX -l                            # 看有哪些控件
v4l2-ctl -d /dev/videoX -c exposure_auto_priority=0   # 名字以上面为准
```

## S1 验收标准（来自 PRD）

- [ ] 浏览器稳定显示 30 FPS 画面 10 分钟（短时已实测稳定 30 FPS，端到端延迟 0.27 s）
- [x] 采集帧率与帧间隔 CSV 已记录
- [x] 拔插摄像头后程序不崩溃且能自动恢复
