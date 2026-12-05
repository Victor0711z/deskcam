// =============================================================
// csv_logger.cpp — CSV 统计记录模块的“具体实现”
// =============================================================

#include "csv_logger.h"

#include <cstdio>
#include <ctime>
#include <filesystem>

CsvLogger::~CsvLogger() {
    close();
}

bool CsvLogger::open(const std::string& path) {
    close();

    // 如果路径包含父目录（例如 ../results/s1/s1-4/stats.csv），先自动创建目录
    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
        if (ec) {
            printf("[CSV] 创建目录失败：%s (%s)\n",
                   p.parent_path().c_str(), ec.message().c_str());
            return false;
        }
    }

    fp_ = std::fopen(path.c_str(), "w");
    if (!fp_) {
        perror("fopen csv");
        printf("[CSV] 无法打开文件：%s\n", path.c_str());
        return false;
    }

    std::fprintf(fp_,
                 "time,elapsed_s,frame_id,capture_fps,send_fps,"
                 "max_interval_ms,camera_online,client_connected\n");
    std::fflush(fp_);
    printf("[CSV] 已开始记录：%s\n", path.c_str());
    return true;
}

void CsvLogger::write_row(double elapsed_s,
                          uint64_t frame_id,
                          double capture_fps,
                          double send_fps,
                          double max_interval_ms,
                          bool camera_online,
                          bool client_connected) {
    if (!fp_) return;

    // 格式化当前本地时间（YYYY-MM-DD HH:MM:SS）
    std::time_t now = std::time(nullptr);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    char time_str[32];
    std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);

    std::fprintf(fp_, "%s,%.1f,%llu,%.1f,%.1f,%.1f,%d,%d\n",
                 time_str,
                 elapsed_s,
                 static_cast<unsigned long long>(frame_id),
                 capture_fps,
                 send_fps,
                 max_interval_ms,
                 camera_online ? 1 : 0,
                 client_connected ? 1 : 0);
    std::fflush(fp_);
}

void CsvLogger::close() {
    if (fp_) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
}
