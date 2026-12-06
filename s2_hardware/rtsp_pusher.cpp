// =============================================================
// rtsp_pusher.cpp — RTSP 推流模块实现（libavformat → mediamtx）
// =============================================================

#include "rtsp_pusher.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
}

#include <cstdio>
#include <cstring>

namespace {

std::string av_err_str(int errnum) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(errnum, buf, sizeof(buf));
    return std::string(buf);
}

}  // namespace

RtspPusher::~RtspPusher() {
    close();
}

bool RtspPusher::open(const RtspConfig& cfg, const std::vector<uint8_t>& extradata) {
    close();
    cfg_ = cfg;

    avformat_network_init();

    // 1. 创建 RTSP 输出封装上下文
    int ret = avformat_alloc_output_context2(&fmt_ctx_, nullptr, "rtsp", cfg_.url.c_str());
    if (ret < 0 || !fmt_ctx_) {
        printf("[RtspPusher] 创建输出上下文失败：%s\n", av_err_str(ret).c_str());
        close();
        return false;
    }

    // 2. 新建一路 H.264 视频流，填写宽、高、像素格式与 SPS/PPS（extradata）
    stream_ = avformat_new_stream(fmt_ctx_, nullptr);
    if (!stream_) {
        printf("[RtspPusher] avformat_new_stream 失败\n");
        close();
        return false;
    }

    AVCodecParameters* par = stream_->codecpar;
    par->codec_type = AVMEDIA_TYPE_VIDEO;
    par->codec_id   = AV_CODEC_ID_H264;
    par->width      = cfg_.width;
    par->height     = cfg_.height;
    par->format     = AV_PIX_FMT_YUV420P;

    if (!extradata.empty()) {
        par->extradata = static_cast<uint8_t*>(
            av_mallocz(extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!par->extradata) {
            printf("[RtspPusher] 分配 extradata 内存失败\n");
            close();
            return false;
        }
        std::memcpy(par->extradata, extradata.data(), extradata.size());
        par->extradata_size = static_cast<int>(extradata.size());
    }

    // H.264 over RTP 标准时钟频率为 90 kHz（90000 tick/秒）
    stream_->time_base      = AVRational{1, 90000};
    stream_->avg_frame_rate = AVRational{cfg_.fps, 1};

    // 将 RTP 负载包上限设为 1400 字节（低于 MTU/mediamtx 的 1440 阈值），避免中转站二次拆包
    fmt_ctx_->packet_size = 1400;

    // 3. 建立 RTSP 推流连接（走 TCP 避免丢包花屏，并设 5 秒超时防卡死）
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "rtsp_transport", "tcp", 0);
    av_dict_set(&opts, "stimeout", "5000000", 0);

    ret = avformat_write_header(fmt_ctx_, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        printf("[RtspPusher] 连接 RTSP 失败（%s）：%s\n",
               cfg_.url.c_str(), av_err_str(ret).c_str());
        printf("[RtspPusher] 请先确认 mediamtx 已启动：cd ~/mediamtx && ./mediamtx\n");
        close();
        return false;
    }

    header_written_ = true;
    first_ts_us_    = -1;
    last_pts_       = -1;
    printf("[RtspPusher] RTSP 推流连接已建立：%s（%dx%d@%dfps, TCP）\n",
           cfg_.url.c_str(), cfg_.width, cfg_.height, cfg_.fps);
    return true;
}

bool RtspPusher::push(const EncodedPacket& pkt) {
    if (!is_open() || pkt.data.empty()) {
        return false;
    }

    // 以第一帧的采集时间作为 0 起点，把微秒换算到 RTP 时钟（stream_->time_base）
    if (first_ts_us_ < 0) {
        first_ts_us_ = pkt.ts_us;
    }
    int64_t rel_us = pkt.ts_us - first_ts_us_;
    if (rel_us < 0) rel_us = 0;

    int64_t pts = av_rescale_q(rel_us, AVRational{1, 1000000}, stream_->time_base);
    if (pts <= last_pts_) {
        pts = last_pts_ + 1;  // 保证时间戳严格单调递增
    }
    last_pts_ = pts;

    AVPacket* avpkt = av_packet_alloc();
    if (!avpkt) return false;

    avpkt->data         = const_cast<uint8_t*>(pkt.data.data());
    avpkt->size         = static_cast<int>(pkt.data.size());
    avpkt->stream_index = stream_->index;
    avpkt->pts          = pts;
    avpkt->dts          = pts;
    avpkt->duration     = av_rescale_q(1, AVRational{1, cfg_.fps}, stream_->time_base);
    avpkt->flags        = pkt.keyframe ? AV_PKT_FLAG_KEY : 0;

    // 只有单路视频且无 B 帧，用 av_write_frame 直接发送（零内部缓冲延迟）
    int ret = av_write_frame(fmt_ctx_, avpkt);

    // 解除对外部 vector 缓冲区的引用后再释放 AVPacket 壳子
    avpkt->data = nullptr;
    avpkt->size = 0;
    av_packet_free(&avpkt);

    if (ret < 0) {
        printf("[RtspPusher] 推流写入失败：%s\n", av_err_str(ret).c_str());
        return false;
    }
    return true;
}

void RtspPusher::close() {
    if (fmt_ctx_) {
        if (header_written_) {
            av_write_trailer(fmt_ctx_);
        }
        avformat_free_context(fmt_ctx_);
        fmt_ctx_ = nullptr;
    }
    stream_         = nullptr;
    first_ts_us_    = -1;
    last_pts_       = -1;
    header_written_ = false;
}
