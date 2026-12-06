# S2 硬件版本（V1 → V2 → V3）

目标：基于 **RK3588 MPP C API** 逐步叠加**硬件编解码（V1）→ DMA-BUF 零拷贝（V2）→ 多线程流水线（V3）**，通过命令行 `--mode` 单变量对照，量化每项优化相对软件 Baseline（`s2_software/`）的真实提升。

## 版本演进

| 模式 | 标签 | 解码 / 编码 | 内存与线程 | 验证目标 |
|---|---|---|---|---|
| `--mode v1` | `s2-v1` | MPP MJPEG 硬解 + MPP H.264 硬编 | 普通内存拷贝，单线程 | 硬件编解码本身的收益 |
| `--mode v2` | `s2-v2` | 同上 | DMA-BUF 零拷贝，单线程 | 去掉每帧 1.38 MB 两次拷贝的收益 |
| `--mode v3` | `s2-v3` | 同上 | DMA-BUF 零拷贝 + 3 线程有界丢旧队列 | 多线程对延迟与稳定性的收益 + 30 分钟长稳 |

## 编译与运行

```bash
# 终端 1：启动 mediamtx
cd ~/mediamtx && ./mediamtx

# 终端 2：编译并运行 V1
cd ~/Desktop/deskcam/s2_hardware
cmake -B build && cmake --build build
./build/cam_s2_hw --mode v1 --csv ../results/s2/v1/20261206/stats.csv
```

浏览器打开 `http://<板子IP>:8889/deskcam` 观看 WebRTC 实时画面，按 `Ctrl+C` 停止。
