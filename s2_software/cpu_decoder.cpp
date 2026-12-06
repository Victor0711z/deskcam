// =============================================================
// cpu_decoder.cpp — CPU 软件解码模块实现（libjpeg-turbo → I420）
// =============================================================

#include "cpu_decoder.h"

#include <turbojpeg.h>
#include <cstdio>

namespace {

const char* subsamp_name(int subsamp) {
    switch (subsamp) {
        case TJSAMP_444:  return "4:4:4";
        case TJSAMP_422:  return "4:2:2";
        case TJSAMP_420:  return "4:2:0";
        case TJSAMP_GRAY: return "GRAY";
        case TJSAMP_440:  return "4:4:0";
        case TJSAMP_411:  return "4:1:1";
        default:          return "UNKNOWN";
    }
}

// 将 4:2:2 的单个色度平面（宽 uv_w，高 h）垂直 2 合 1 下采样为 4:2:0（宽 uv_w，高 h/2）
void downsample_422_plane_to_420(const uint8_t* src, uint8_t* dst, int uv_w, int h) {
    const int uv_h = h / 2;
    for (int y = 0; y < uv_h; y++) {
        const uint8_t* row0 = src + static_cast<size_t>(2 * y) * uv_w;
        const uint8_t* row1 = row0 + uv_w;
        uint8_t*       out  = dst + static_cast<size_t>(y) * uv_w;
        for (int x = 0; x < uv_w; x++) {
            out[x] = static_cast<uint8_t>((static_cast<int>(row0[x]) + static_cast<int>(row1[x]) + 1) >> 1);
        }
    }
}

// 将 4:4:4 的单个色度平面（宽 w，高 h）2x2 下采样为 4:2:0（宽 w/2，高 h/2）
void downsample_444_plane_to_420(const uint8_t* src, uint8_t* dst, int w, int h) {
    const int uv_w = w / 2;
    const int uv_h = h / 2;
    for (int y = 0; y < uv_h; y++) {
        const uint8_t* row0 = src + static_cast<size_t>(2 * y) * w;
        const uint8_t* row1 = row0 + w;
        uint8_t*       out  = dst + static_cast<size_t>(y) * uv_w;
        for (int x = 0; x < uv_w; x++) {
            int sum = row0[2 * x] + row0[2 * x + 1] + row1[2 * x] + row1[2 * x + 1];
            out[x] = static_cast<uint8_t>((sum + 2) >> 2);
        }
    }
}

}  // namespace

CpuDecoder::~CpuDecoder() {
    close();
}

bool CpuDecoder::init(int width, int height) {
    close();

    tj_handle_ = tjInitDecompress();
    if (!tj_handle_) {
        printf("[CpuDecoder] tjInitDecompress 失败：%s\n", tjGetErrorStr());
        return false;
    }

    width_  = width;
    height_ = height;

    // 预分配 I420 缓冲区：Y(w*h) + U(w*h/4) + V(w*h/4) = w*h*3/2
    const size_t y_size  = static_cast<size_t>(width_) * height_;
    const size_t uv_size = static_cast<size_t>(width_ / 2) * (height_ / 2);
    i420_buf_.resize(y_size + 2 * uv_size);

    printf("[CpuDecoder] libjpeg-turbo 初始化成功（目标输出 %dx%d I420）\n",
           width_, height_);
    return true;
}

std::optional<Frame> CpuDecoder::decode(const Frame& mjpeg) {
    if (!tj_handle_ || !mjpeg.vaddr || mjpeg.size == 0) {
        return std::nullopt;
    }

    const unsigned char* jpeg_buf = static_cast<const unsigned char*>(mjpeg.vaddr);
    const unsigned long  jpeg_len = static_cast<unsigned long>(mjpeg.size);

    // 1. 解析 JPEG 头：确认实际宽高和色度采样格式（4:2:2 / 4:2:0）
    int w = 0, h = 0, subsamp = 0, colorspace = 0;
    if (tjDecompressHeader3(tj_handle_, jpeg_buf, jpeg_len,
                            &w, &h, &subsamp, &colorspace) != 0) {
        printf("[CpuDecoder] tjDecompressHeader3 失败：%s\n", tjGetErrorStr());
        return std::nullopt;
    }

    if (!logged_info_) {
        printf("[CpuDecoder] 检测到摄像头 MJPEG 格式：%dx%d，色度采样=%s，colorspace=%d\n",
               w, h, subsamp_name(subsamp), colorspace);
        if (subsamp == TJSAMP_422) {
            printf("[CpuDecoder] 确认是 4:2:2，将自动下采样为 4:2:0（I420）供 x264 编码\n");
        }
        logged_info_ = true;
    }

    const size_t y_size  = static_cast<size_t>(w) * h;
    const size_t uv_w    = static_cast<size_t>(w / 2);
    const size_t uv_h    = static_cast<size_t>(h / 2);
    const size_t uv_size = uv_w * uv_h;
    const size_t total   = y_size + 2 * uv_size;

    if (i420_buf_.size() != total) {
        i420_buf_.resize(total);
    }

    uint8_t* dst_y = i420_buf_.data();
    uint8_t* dst_u = dst_y + y_size;
    uint8_t* dst_v = dst_u + uv_size;

    // 2. 按实际色度采样解出 YUV，并统一整理为 I420（4:2:0）
    if (subsamp == TJSAMP_420) {
        // 本身就是 4:2:0：直接一步解进 i420_buf_，pad=1 表示紧凑排布无填充
        if (tjDecompressToYUV2(tj_handle_, jpeg_buf, jpeg_len,
                               i420_buf_.data(), w, 1, h, TJFLAG_FASTDCT) != 0) {
            printf("[CpuDecoder] tjDecompressToYUV2(420) 失败：%s\n", tjGetErrorStr());
            return std::nullopt;
        }
    } else if (subsamp == TJSAMP_422) {
        // 4:2:2：Y 平面和 I420 完全一样，直接解到 dst_y（免拷贝）；
        //        U/V 平面先解到临时缓冲，再垂直 2 合 1 写入 dst_u / dst_v
        const size_t plane_422_uv = uv_w * static_cast<size_t>(h);
        if (uv_tmp_.size() != 2 * plane_422_uv) {
            uv_tmp_.resize(2 * plane_422_uv);
        }
        unsigned char* planes[3] = {
            dst_y,
            uv_tmp_.data(),
            uv_tmp_.data() + plane_422_uv,
        };
        int strides[3] = { w, static_cast<int>(uv_w), static_cast<int>(uv_w) };

        if (tjDecompressToYUVPlanes(tj_handle_, jpeg_buf, jpeg_len,
                                    planes, w, strides, h, TJFLAG_FASTDCT) != 0) {
            printf("[CpuDecoder] tjDecompressToYUVPlanes(422) 失败：%s\n", tjGetErrorStr());
            return std::nullopt;
        }
        downsample_422_plane_to_420(planes[1], dst_u, static_cast<int>(uv_w), h);
        downsample_422_plane_to_420(planes[2], dst_v, static_cast<int>(uv_w), h);
    } else if (subsamp == TJSAMP_444) {
        const size_t plane_444_uv = y_size;
        if (uv_tmp_.size() != 2 * plane_444_uv) {
            uv_tmp_.resize(2 * plane_444_uv);
        }
        unsigned char* planes[3] = {
            dst_y,
            uv_tmp_.data(),
            uv_tmp_.data() + plane_444_uv,
        };
        int strides[3] = { w, w, w };

        if (tjDecompressToYUVPlanes(tj_handle_, jpeg_buf, jpeg_len,
                                    planes, w, strides, h, TJFLAG_FASTDCT) != 0) {
            printf("[CpuDecoder] tjDecompressToYUVPlanes(444) 失败：%s\n", tjGetErrorStr());
            return std::nullopt;
        }
        downsample_444_plane_to_420(planes[1], dst_u, w, h);
        downsample_444_plane_to_420(planes[2], dst_v, w, h);
    } else {
        printf("[CpuDecoder] 暂不支持的 JPEG 色度采样：%s\n", subsamp_name(subsamp));
        return std::nullopt;
    }

    // 3. 装入标准 Frame 返回
    Frame out;
    out.frame_id   = mjpeg.frame_id;
    out.ts_us      = mjpeg.ts_us;
    out.width      = w;
    out.height     = h;
    out.hor_stride = w;
    out.ver_stride = h;
    out.fmt        = PixelFormat::I420;
    out.dma_fd     = -1;
    out.vaddr      = i420_buf_.data();
    out.size       = total;
    out.buf_index  = -1;
    return out;
}

void CpuDecoder::close() {
    if (tj_handle_) {
        tjDestroy(tj_handle_);
        tj_handle_ = nullptr;
    }
    i420_buf_.clear();
    uv_tmp_.clear();
    width_       = 0;
    height_      = 0;
    logged_info_ = false;
}
