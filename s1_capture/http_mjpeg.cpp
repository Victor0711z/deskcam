// =============================================================
// http_mjpeg.cpp — 浏览器 MJPEG 推流模块的“具体实现”
//
// 这个文件完全不知道 V4L2 和摄像头的存在，只管把收到的 Frame 发给浏览器。
// =============================================================

#include "http_mjpeg.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace {

// 网页内容：只有一个 <img>，地址指向 /stream（浏览器会自动按帧刷新显示）
const char* INDEX_HTML =
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<title>deskcam S1</title></head>"
    "<body style='margin:0;background:#000;text-align:center'>"
    "<img src='/stream' style='max-width:100%;height:auto'>"
    "</body></html>";

// 把 len 个字节全部发出去。send 一次不一定发完，所以循环发。
bool send_all(int fd, const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
    while (len > 0) {
        // MSG_NOSIGNAL：浏览器关了页面时，不要让程序收到 SIGPIPE 直接退出
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;  // 被信号打断，再试
            return false;                  // 超时或对端断开
        }
        if (n == 0) {
            return false;                  // 连接已关闭
        }
        p   += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool send_text(int fd, const char* text) {
    return send_all(fd, text, strlen(text));
}

}  // namespace

HttpMjpegServer::~HttpMjpegServer() {
    close();
}

bool HttpMjpegServer::listen(int port, int send_timeout_ms) {
    close();
    send_timeout_ms_ = send_timeout_ms;

    int fd = socket(AF_INET, SOCK_STREAM, 0);   // TCP
    if (fd < 0) {
        perror("socket");
        return false;
    }

    // 程序重启时，端口能马上复用（不用等系统 TIME_WAIT）
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);   // 接受任何网卡来的连接
    addr.sin_port        = htons(static_cast<uint16_t>(port));

    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("bind");   // 常见原因：端口被别的程序占了
        ::close(fd);
        return false;
    }
    if (::listen(fd, 4) < 0) {
        perror("listen");
        ::close(fd);
        return false;
    }

    listen_fd_ = fd;
    return true;
}

void HttpMjpegServer::close() {
    if (stream_fd_ >= 0) {
        ::close(stream_fd_);
        stream_fd_ = -1;
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
}

void HttpMjpegServer::handle_new_connection() {
    if (listen_fd_ < 0) return;

    int c = accept(listen_fd_, nullptr, nullptr);
    if (c < 0) return;

    // 收发都设超时，防止某个浏览器卡死整个程序
    struct timeval tv;
    tv.tv_sec  = send_timeout_ms_ / 1000;
    tv.tv_usec = (send_timeout_ms_ % 1000) * 1000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    // 读浏览器发来的请求，第一行类似 "GET /stream HTTP/1.1"
    char req[1024];
    ssize_t n = recv(c, req, sizeof(req) - 1, 0);
    if (n <= 0) {
        ::close(c);
        return;
    }
    req[n] = '\0';

    if (strncmp(req, "GET /stream", 11) == 0) {
        // 视频流：发 multipart 响应头，之后每张图用 --frame 隔开
        const char* header =
            "HTTP/1.0 200 OK\r\n"
            "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
            "Cache-Control: no-cache\r\n"
            "Connection: close\r\n"
            "\r\n";
        if (!send_text(c, header)) {
            ::close(c);
            return;
        }
        // 只保留 1 个看视频的浏览器：新的连上来，就断开旧的
        if (stream_fd_ >= 0) {
            printf("[HTTP] 新浏览器连上来了，断开旧的\n");
            ::close(stream_fd_);
        }
        stream_fd_ = c;
        printf("[HTTP] 浏览器开始看视频\n");

    } else if (strncmp(req, "GET / ", 6) == 0) {
        // 网页本身
        char header[256];
        snprintf(header, sizeof(header),
                 "HTTP/1.0 200 OK\r\n"
                 "Content-Type: text/html; charset=utf-8\r\n"
                 "Content-Length: %zu\r\n"
                 "Connection: close\r\n"
                 "\r\n",
                 strlen(INDEX_HTML));
        send_text(c, header);
        send_text(c, INDEX_HTML);
        ::close(c);

    } else {
        // 其他路径（比如浏览器自动请求的 /favicon.ico）
        send_text(c, "HTTP/1.0 404 Not Found\r\nConnection: close\r\n\r\n");
        ::close(c);
    }
}

bool HttpMjpegServer::send_frame(const Frame& frame) {
    if (stream_fd_ < 0) return false;

    char part_header[128];
    snprintf(part_header, sizeof(part_header),
             "--frame\r\n"
             "Content-Type: image/jpeg\r\n"
             "Content-Length: %zu\r\n"
             "\r\n",
             frame.size);

    bool ok = send_text(stream_fd_, part_header)
           && send_all(stream_fd_, frame.vaddr, frame.size)
           && send_text(stream_fd_, "\r\n");

    if (!ok) {
        printf("[HTTP] 浏览器断开了（关掉了页面，或者网络太慢）\n");
        ::close(stream_fd_);
        stream_fd_ = -1;
        return false;
    }
    return true;
}
