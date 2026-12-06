#pragma once
// =============================================================
// rtsp_pusher.h — RTSP 推流模块（封装 FFmpeg libavformat）
//
// 角色：快递发货员
//   输入：编码好的 H.264 数据包（EncodedPacket）
//   输出：通过 RTSP（TCP）推给本机 mediamtx（rtsp://127.0.0.1:8554/deskcam）
//         再由 mediamtx 自动转为 WebRTC 供浏览器低延迟观看。
//
// 注意：这个模块只认 EncodedPacket，完全不关心编码器是 CPU 还是硬件，
//       写好之后后面的硬件版本也可以直接复用！
// =============================================================

#include "frame.h"

#include <cstdint>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVStream;

struct RtspConfig {
    std::string url    = "rtsp://127.0.0.1:8554/deskcam";
    int         width  = 1280;
    int         height = 720;
    int         fps    = 30;
};

class RtspPusher {
public:
    RtspPusher() = default;
    ~RtspPusher();

    RtspPusher(const RtspPusher&)            = delete;
    RtspPusher& operator=(const RtspPusher&) = delete;

    // 连接 mediamtx 并写入 RTSP 流头（extradata 传入编码器的 SPS/PPS）
    bool open(const RtspConfig& cfg, const std::vector<uint8_t>& extradata = {});

    // 推送一帧 H.264 数据包
    bool push(const EncodedPacket& pkt);

    // 发送流尾并关闭连接
    void close();

    bool is_open() const { return fmt_ctx_ != nullptr && header_written_; }

private:
    AVFormatContext* fmt_ctx_        = nullptr;
    AVStream*        stream_         = nullptr;
    RtspConfig       cfg_{};
    int64_t          first_ts_us_    = -1;
    int64_t          last_pts_       = -1;
    bool             header_written_ = false;
};
