#pragma once
// =============================================================
// frame.h — 一帧画面的“标准包装箱”（对应 PRD 7.1 节）
//
// 为什么要有这个文件？
//   采集模块把摄像头拍到的画面装进 Frame，后面的推流（S1）、
//   编解码（S2）、裁剪（S3）、人脸检测（S4）都只认这个结构。
//   这样各个模块彼此解耦，不需要知道对方内部是怎么实现的。
//
// 注意：这个文件只有数据结构定义，没有函数实现，所以不需要 .cpp。
// =============================================================

#include <cstddef>
#include <cstdint>

// 图像像素格式（S1 只用 MJPEG，S2 硬件解码后会用到 NV12）
enum class PixelFormat {
    MJPEG,
    NV12,
    RGB888,
    BGR888,
};

struct Frame {
    uint64_t    frame_id  = 0;                   // 帧号（从 1 开始递增）
    int64_t     ts_us     = 0;                   // 采集时刻（微秒，CLOCK_MONOTONIC）
    int         width     = 0;                   // 图像宽度（如 1280）
    int         height    = 0;                   // 图像高度（如 720）
    PixelFormat fmt       = PixelFormat::MJPEG;  // 图像格式
    int         dma_fd    = -1;                  // -1 表示普通内存；S2 零拷贝时放 DMA-BUF fd
    void*       vaddr     = nullptr;             // 图像数据在内存中的起始地址
    size_t      size      = 0;                   // 图像数据的有效字节数
    int         buf_index = -1;                  // V4L2 缓冲区编号（还“篮子”时用）
};
