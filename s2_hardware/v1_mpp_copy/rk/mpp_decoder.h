#pragma once
// =============================================================
// rk/mpp_decoder.h — RK3588 MPP 硬件 MJPEG 解码模块（官方 Task API）
//
// 角色：硬件拆箱引擎（调用 RK3588 内置 VPU/JPEG 硬解）
//   输入：V4L2 采回来的 MJPEG 压缩帧（Frame, PixelFormat::MJPEG）
//   输出：硬件解码后的 NV12 原始像素（Frame, PixelFormat::NV12）
//
// 说明：
//   在 Rockchip MPP 中，MJPEG 硬解通过 Task API（poll/dequeue/enqueue）
//   将输入 JPEG 的 MppBuffer 与输出画面的 MppBuffer 绑定成一个硬件任务，
//   严格 1 帧进 1 帧出、零缓冲延迟。
//
// 两种模式（为 V1 vs V2 零拷贝单变量对照预留）：
//   - V1（zero_copy = false）：把硬件解码缓冲区拷到普通内存再输出
//   - V2（zero_copy = true） ：直接把硬件缓冲区的 DMA-BUF fd 传给下游
// =============================================================

#include "../codec_interfaces.h"

#include <cstddef>
#include <cstdint>
#include <vector>

struct MppApi_t;
typedef struct MppApi_t MppApi;
typedef void* MppCtx;
typedef void* MppBuffer;
typedef void* MppBufferGroup;

class MppDecoder : public IDecoder {
public:
    explicit MppDecoder(bool zero_copy = false);
    ~MppDecoder() override;

    MppDecoder(const MppDecoder&)            = delete;
    MppDecoder& operator=(const MppDecoder&) = delete;

    bool init(int width, int height) override;
    std::optional<Frame> decode(const Frame& mjpeg) override;
    void close() override;
    const char* name() const override {
        return zero_copy_ ? "mpp_dec_zerocopy" : "mpp_dec_copy";
    }

private:
    bool                 zero_copy_    = false;
    MppCtx               ctx_          = nullptr;
    MppApi*              mpi_          = nullptr;
    MppBufferGroup       buf_grp_      = nullptr;
    MppBuffer            pkt_buf_      = nullptr;  // 复用的输入 JPEG DMA 缓冲
    size_t               pkt_buf_size_ = 0;
    size_t               frm_buf_size_ = 0;        // 单帧解码输出 DMA 缓冲大小
    int                  width_        = 0;
    int                  height_       = 0;
    bool                 logged_info_  = false;

    // V1 普通内存拷贝模式复用缓冲区（NV12: w*h*3/2）
    std::vector<uint8_t> nv12_buf_;
};
