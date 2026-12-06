// =============================================================
// x264_encoder.cpp — CPU 软件 H.264 编码模块实现（libx264）
// =============================================================

#include "x264_encoder.h"

extern "C" {
#include <x264.h>
}

#include <cstdio>
#include <cstring>

X264Encoder::~X264Encoder() {
    close();
}

bool X264Encoder::init(const EncoderConfig& cfg) {
    close();
    cfg_ = cfg;

    // 1. 使用业界实时低延迟默认模板：ultrafast + zerolatency
    x264_param_t param;
    if (x264_param_default_preset(&param, "ultrafast", "zerolatency") < 0) {
        printf("[X264Encoder] x264_param_default_preset 失败\n");
        return false;
    }

    // 2. 输入像素格式、分辨率与帧率
    param.i_csp          = X264_CSP_I420;
    param.i_width        = cfg_.width;
    param.i_height       = cfg_.height;
    param.i_fps_num      = static_cast<uint32_t>(cfg_.fps);
    param.i_fps_den      = 1;
    param.i_timebase_num = 1;
    param.i_timebase_den = static_cast<uint32_t>(cfg_.fps);

    // 3. 对照实验统一参数：GOP 30、无 B 帧、4 Mbps CBR
    param.i_keyint_max     = cfg_.gop;
    param.i_keyint_min     = cfg_.gop;
    param.i_bframe         = 0;
    param.b_annexb         = 1;  // 输出带 00 00 00 01 起始码的 Annex-B 裸流
    param.b_repeat_headers = 1;  // 每个关键帧前都附带 SPS/PPS，浏览器随时打开都能秒播

    param.rc.i_rc_method = X264_RC_ABR;
    param.rc.i_bitrate   = cfg_.bitrate_kbps;
    if (cfg_.cbr) {
        // CBR：把 VBV 最大码率锁死等于目标码率，缓冲区设为 1 秒码率
        param.rc.i_vbv_max_bitrate = cfg_.bitrate_kbps;
        param.rc.i_vbv_buffer_size = cfg_.bitrate_kbps;
    }

    // 减少 x264 自身的刷屏日志，只保留警告及以上
    param.i_log_level = X264_LOG_WARNING;

    // 使用 Main Profile（与 GStreamer 参考线一致，所有浏览器 WebRTC 均兼容）
    if (x264_param_apply_profile(&param, "main") < 0) {
        printf("[X264Encoder] x264_param_apply_profile(main) 失败\n");
        return false;
    }

    // 4. 打开编码器实例
    enc_ = x264_encoder_open(&param);
    if (!enc_) {
        printf("[X264Encoder] x264_encoder_open 失败\n");
        return false;
    }

    // 5. 提取 SPS / PPS 全局头存入 extradata_（供 RTSP 推流写进 SDP）
    x264_nal_t* nals  = nullptr;
    int         nnals = 0;
    if (x264_encoder_headers(enc_, &nals, &nnals) > 0) {
        for (int i = 0; i < nnals; i++) {
            if (nals[i].i_type == NAL_SPS || nals[i].i_type == NAL_PPS) {
                extradata_.insert(extradata_.end(),
                                  nals[i].p_payload,
                                  nals[i].p_payload + nals[i].i_payload);
            }
        }
    }

    pts_ = 0;
    printf("[X264Encoder] libx264 初始化成功（%dx%d@%dfps, %d kbps %s, GOP=%d, extradata=%zu B）\n",
           cfg_.width, cfg_.height, cfg_.fps,
           cfg_.bitrate_kbps, cfg_.cbr ? "CBR" : "ABR",
           cfg_.gop, extradata_.size());
    return true;
}

std::vector<EncodedPacket> X264Encoder::encode(const Frame& raw_frame) {
    std::vector<EncodedPacket> result;
    if (!enc_ || !raw_frame.vaddr || raw_frame.fmt != PixelFormat::I420) {
        return result;
    }

    const int w = raw_frame.hor_stride > 0 ? raw_frame.hor_stride : raw_frame.width;
    const int h = raw_frame.ver_stride > 0 ? raw_frame.ver_stride : raw_frame.height;
    const size_t y_size  = static_cast<size_t>(w) * h;
    const size_t uv_size = static_cast<size_t>(w / 2) * (h / 2);

    uint8_t* y_ptr = static_cast<uint8_t*>(raw_frame.vaddr);
    uint8_t* u_ptr = y_ptr + y_size;
    uint8_t* v_ptr = u_ptr + uv_size;

    // 组装 x264 输入图像结构（零拷贝引用 Frame 里的 Y/U/V 三个平面）
    x264_picture_t pic_in;
    x264_picture_t pic_out;
    x264_picture_init(&pic_in);
    pic_in.img.i_csp       = X264_CSP_I420;
    pic_in.img.i_plane     = 3;
    pic_in.img.i_stride[0] = w;
    pic_in.img.i_stride[1] = w / 2;
    pic_in.img.i_stride[2] = w / 2;
    pic_in.img.plane[0]    = y_ptr;
    pic_in.img.plane[1]    = u_ptr;
    pic_in.img.plane[2]    = v_ptr;
    pic_in.i_pts           = pts_++;

    x264_nal_t* nals  = nullptr;
    int         i_nal = 0;
    int frame_size = x264_encoder_encode(enc_, &nals, &i_nal, &pic_in, &pic_out);
    if (frame_size < 0) {
        printf("[X264Encoder] x264_encoder_encode 出错\n");
        return result;
    }
    if (frame_size == 0 || i_nal <= 0) {
        return result;
    }

    // 把本帧所有 NALU（关键帧含 SPS+PPS+IDR，普通帧含 Slice）拼进一个 EncodedPacket
    EncodedPacket pkt;
    pkt.frame_id = raw_frame.frame_id;
    pkt.ts_us    = raw_frame.ts_us;
    pkt.keyframe = (pic_out.b_keyframe != 0);
    pkt.data.reserve(static_cast<size_t>(frame_size));
    for (int i = 0; i < i_nal; i++) {
        pkt.data.insert(pkt.data.end(),
                        nals[i].p_payload,
                        nals[i].p_payload + nals[i].i_payload);
    }

    result.push_back(std::move(pkt));
    return result;
}

void X264Encoder::close() {
    if (enc_) {
        x264_encoder_close(enc_);
        enc_ = nullptr;
    }
    extradata_.clear();
    pts_ = 0;
}
