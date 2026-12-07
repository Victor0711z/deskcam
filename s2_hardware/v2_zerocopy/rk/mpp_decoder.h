#pragma once
// =============================================================
// rk/mpp_decoder.h — RK3588 MPP 硬件 MJPEG 解码模块（纯 V2 零拷贝版）
//
// 和 V1 的唯一区别：
//   不再申请普通内存 nv12_buf_，也不再做 1.38 MB 的 CPU memcpy！
//   硬件解码写完后，直接把显存的“取货单编号（dma_fd）”放进 Frame，
//   并用 Frame::holder 托管显存归还——下游编码器用完后自动归还解码池。
// =============================================================

#include "../codec_interfaces.h"

#include <cstddef>

struct MppApi_t;
typedef struct MppApi_t MppApi;
typedef void* MppCtx;
typedef void* MppBuffer;
typedef void* MppBufferGroup;

class MppDecoder : public IDecoder {
public:
    MppDecoder() = default;
    ~MppDecoder() override;

    MppDecoder(const MppDecoder&)            = delete;
    MppDecoder& operator=(const MppDecoder&) = delete;

    bool init(int width, int height) override;
    std::optional<Frame> decode(const Frame& mjpeg) override;
    void close() override;
    const char* name() const override { return "mpp_dec_zerocopy"; }

private:
    MppCtx         ctx_          = nullptr;
    MppApi*        mpi_          = nullptr;
    MppBufferGroup buf_grp_      = nullptr;
    MppBuffer      pkt_buf_      = nullptr;  // 输入 JPEG DMA 缓冲（~100 KB）
    size_t         pkt_buf_size_ = 0;
    size_t         frm_buf_size_ = 0;        // 输出解码帧 DMA 缓冲大小
    int            width_        = 0;
    int            height_       = 0;
    bool           logged_info_  = false;
};
