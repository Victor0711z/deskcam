#pragma once
// =============================================================
// http_mjpeg.h — 浏览器 MJPEG 推流模块的“菜单”（头文件）
//
// 只对外暴露：
//   - listen()：打开 HTTP 端口
//   - handle_new_connection()：接进新的浏览器请求
//   - send_frame()：把一帧 Frame（MJPEG）发给正在观看的浏览器
//   - close()：关闭连接和端口
// =============================================================

#include "frame.h"

class HttpMjpegServer {
public:
    HttpMjpegServer() = default;
    ~HttpMjpegServer();   // 对象销毁时自动关闭 socket

    // 禁止拷贝，避免 socket 被重复关闭
    HttpMjpegServer(const HttpMjpegServer&)            = delete;
    HttpMjpegServer& operator=(const HttpMjpegServer&) = delete;

    // 打开端口开始监听（默认单次收发超时 100ms，避免慢浏览器卡死主循环）
    bool listen(int port, int send_timeout_ms = 100);

    // 关闭客户端连接和监听端口
    void close();

    // 返回监听 fd，供外层 main() 放进 poll()
    int  listen_fd() const  { return listen_fd_; }
    bool has_client() const { return stream_fd_ >= 0; }

    // 有新的 TCP 连接进来时调用（处理 "/" 网页和 "/stream" 视频流）
    void handle_new_connection();

    // 把一张 JPEG Frame 发给当前观看的浏览器；成功返回 true，无连接或发送失败返回 false
    bool send_frame(const Frame& frame);

private:
    int listen_fd_       = -1;
    int stream_fd_       = -1;
    int send_timeout_ms_ = 100;
};
