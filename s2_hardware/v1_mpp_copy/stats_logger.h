#pragma once
// =============================================================
// stats_logger.h — 统一性能计时与 CSV 落盘模块（在 S1 CsvLogger 基础上升级）
//
// 职责：
//   1. 记录每秒帧率、最大帧间隔（延续 S1）
//   2. 新增每帧各环节耗时（解码 / 编码 / 推流 ms），计算每秒均值与全程 p50/p99
//   3. 读取当前进程内存占用 VmRSS（MB）
//   4. 写入 CSV（所有版本用同一把“尺子”，保证对照实验公平）
// =============================================================

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

struct SecondStats {
    double   elapsed_s       = 0.0;
    uint64_t frame_id        = 0;
    double   fps             = 0.0;
    double   max_interval_ms = 0.0;
    double   dec_avg_ms      = 0.0;
    double   enc_avg_ms      = 0.0;
    double   push_avg_ms     = 0.0;
    double   rss_mb          = 0.0;
};

class StatsLogger {
public:
    StatsLogger() = default;
    ~StatsLogger();

    StatsLogger(const StatsLogger&)            = delete;
    StatsLogger& operator=(const StatsLogger&) = delete;

    // 打开 CSV 文件并写表头（父目录不存在会自动创建）
    bool open(const std::string& path);

    // 记录单帧三环节耗时（用于最后汇总 p50 / p99）
    void record_frame_timings(double dec_ms, double enc_ms, double push_ms);

    // 写入一秒汇总行并立即 flush
    void write_row(const SecondStats& s);

    // 程序结束时打印全程 p50 / p99 汇总
    void print_summary() const;

    void close();
    bool is_open() const { return fp_ != nullptr; }

    // 读取当前进程的物理内存占用 VmRSS（单位 MB）
    static double current_rss_mb();

private:
    static double percentile(std::vector<double> values, double p);

    FILE*               fp_ = nullptr;
    std::vector<double> all_dec_ms_;
    std::vector<double> all_enc_ms_;
    std::vector<double> all_push_ms_;
};
