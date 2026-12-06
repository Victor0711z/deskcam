#pragma once
// =============================================================
// frame.h — 数据流通的“标准包装箱”（对应 PRD 7.1 节）
//
// 相比 S1 的升级点：
//   1. PixelFormat 新增 I420（CPU 软解 / x264 用的 YUV 4:2:0 格式）
//   2. Frame 新增 hor_stride / ver_stride（对齐步长，后面硬件 MPP 会用到）
//      以及 holder（智能指针：用完自动释放像素内存或归还缓冲池，防内存泄漏）
//   3. 新增 EncodedPacket：装编码完成后的 H.264 视频包，交给推流模块发出去
// =============================================================

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// 图像像素格式
enum class PixelFormat {
    MJPEG,   // 摄像头原始压缩帧（JPG）
    I420,    // YUV 4:2:0 平面格式（Y + U + V 三块连续存放，CPU 软解与 x264 使用）
    NV12,    // YUV 4:2:0 半平面格式（Y + UV 交错，后续 RK3588 MPP 硬件使用）
    RGB888,
    BGR888,
};

// 一帧原始/压缩图像（采集 → 解码 → 编码之间传递）
struct Frame {
    uint64_t frame_id   = 0;                   // 帧号（从 1 开始递增）
    int64_t  ts_us      = 0;                   // 采集时刻（微秒，CLOCK_MONOTONIC）
    int      width      = 0;                   // 图像有效宽度（如 1280）
    int      height     = 0;                   // 图像有效高度（如 720）
    int      hor_stride = 0;                   // 水平步长（普通紧凑内存等于 width）
    int      ver_stride = 0;                   // 垂直步长（普通紧凑内存等于 height）
    PixelFormat fmt     = PixelFormat::MJPEG;  // 当前像素格式
    int      dma_fd     = -1;                  // -1 表示普通内存；后续零拷贝时放 DMA-BUF fd
    void*    vaddr      = nullptr;             // 图像数据在内存中的起始地址
    size_t   size       = 0;                   // 图像数据的有效字节数
    int      buf_index  = -1;                  // V4L2 缓冲区编号（还“篮子”时用）

    // 内存生命周期管家：当 Frame 不再被任何人使用时，自动释放背后的内存
    std::shared_ptr<void> holder;
};

// 一帧编码后的压缩码流（编码器 → RTSP 推流模块之间传递）
struct EncodedPacket {
    uint64_t             frame_id = 0;      // 对应的源帧号
    int64_t              ts_us    = 0;      // 对应的采集时间戳（微秒）
    std::vector<uint8_t> data;              // H.264 裸流数据（含起始码 00 00 00 01 的 NALU）
    bool                 keyframe = false;  // 是否为关键帧（IDR 帧，含 SPS/PPS）
};
