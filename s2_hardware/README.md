# S2 硬件版本（按版本独立目录，方便逐步学习对照）

为了让你先跑通效果、回头再一步步精读代码时不被各种开关和 `if/else` 干扰，`s2_hardware/` 按优化阶梯拆成**完全独立的纯净子工程**：

```text
s2_hardware/
├── v1_mpp_copy/     # 纯 V1：MPP 硬解 + 硬编（普通内存拷贝，单线程）
├── v2_zerocopy/     # 纯 V2：MPP 硬解 + 硬编（DMA-BUF 零拷贝，单线程）
└── v3_pipeline/     # 纯 V3：MPP + DMA-BUF 零拷贝 + 3 线程有界丢旧队列（待建）
```

## 学习导读：如何对比每一层优化改了什么？

- **看 V0 → V1（硬件编解码）**：对比 `s2_software/cpu_decoder.cpp` & `x264_encoder.cpp` vs `v1_mpp_copy/rk/mpp_decoder.cpp` & `mpp_encoder.cpp`
- **看 V1 → V2（DMA-BUF 零拷贝）**：只需看两处（其余文件完全一致）：
  1. `v2_zerocopy/rk/mpp_decoder.cpp` 末尾的 **零拷贝导出**（传 `dma_fd` + `Frame::holder` 自动归还显存）
  2. `v2_zerocopy/rk/mpp_encoder.cpp` 的 `encode()` 中 **零拷贝导入**（`mpp_buffer_import_with_tag`）
- **看 V2 → V3（多线程流水线）**：待 V3 建好后对比 `v2_zerocopy/main.cpp` vs `v3_pipeline/main.cpp` & `bounded_queue.h`
