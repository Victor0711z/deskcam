#pragma once
// =============================================================
// csv_logger.h — CSV 统计记录模块的“菜单”（头文件）
//
// 负责把每秒的帧率、最大帧间隔、在线状态写入 CSV 文件，
// 方便把实验数据保存到 results/s1/ 目录。
// =============================================================

#include <cstdint>
#include <cstdio>
#include <string>

class CsvLogger {
public:
    CsvLogger() = default;
    ~CsvLogger();   // 对象销毁时自动关闭文件

    CsvLogger(const CsvLogger&)            = delete;
    CsvLogger& operator=(const CsvLogger&) = delete;

    // 打开 CSV 文件并写入表头（如果父目录不存在会自动创建）
    bool open(const std::string& path);

    // 追加写一行统计数据，并立刻 flush 落盘（防止按 Ctrl+C 丢数据）
    void write_row(double elapsed_s,
                   uint64_t frame_id,
                   double capture_fps,
                   double send_fps,
                   double max_interval_ms,
                   bool camera_online,
                   bool client_connected);

    void close();
    bool is_open() const { return fp_ != nullptr; }

private:
    FILE* fp_ = nullptr;
};
