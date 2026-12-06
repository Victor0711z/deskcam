// =============================================================
// stats_logger.cpp — 统一性能计时与 CSV 落盘模块实现
// =============================================================

#include "stats_logger.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>

StatsLogger::~StatsLogger() {
    close();
}

bool StatsLogger::open(const std::string& path) {
    close();

    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
        if (ec) {
            printf("[Stats] 创建目录失败：%s (%s)\n",
                   p.parent_path().c_str(), ec.message().c_str());
            return false;
        }
    }

    fp_ = std::fopen(path.c_str(), "w");
    if (!fp_) {
        perror("fopen csv");
        return false;
    }

    std::fprintf(fp_,
                 "time,elapsed_s,frame_id,fps,max_interval_ms,"
                 "dec_ms,enc_ms,push_ms,rss_mb\n");
    std::fflush(fp_);
    printf("[Stats] 已开始记录 CSV：%s\n", path.c_str());
    return true;
}

void StatsLogger::record_frame_timings(double dec_ms, double enc_ms, double push_ms) {
    all_dec_ms_.push_back(dec_ms);
    all_enc_ms_.push_back(enc_ms);
    all_push_ms_.push_back(push_ms);
}

void StatsLogger::write_row(const SecondStats& s) {
    if (!fp_) return;

    std::time_t now = std::time(nullptr);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    char time_str[32];
    std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);

    std::fprintf(fp_, "%s,%.1f,%llu,%.1f,%.1f,%.2f,%.2f,%.2f,%.1f\n",
                 time_str,
                 s.elapsed_s,
                 static_cast<unsigned long long>(s.frame_id),
                 s.fps,
                 s.max_interval_ms,
                 s.dec_avg_ms,
                 s.enc_avg_ms,
                 s.push_avg_ms,
                 s.rss_mb);
    std::fflush(fp_);
}

double StatsLogger::percentile(std::vector<double> values, double p) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    size_t idx = static_cast<size_t>((p / 100.0) * static_cast<double>(values.size() - 1));
    return values[idx];
}

void StatsLogger::print_summary() const {
    if (all_dec_ms_.empty()) return;
    printf("\n========== 全程耗时汇总（共 %zu 帧）==========\n", all_dec_ms_.size());
    printf("解码耗时：p50 = %.2f ms | p99 = %.2f ms\n",
           percentile(all_dec_ms_, 50.0), percentile(all_dec_ms_, 99.0));
    printf("编码耗时：p50 = %.2f ms | p99 = %.2f ms\n",
           percentile(all_enc_ms_, 50.0), percentile(all_enc_ms_, 99.0));
    printf("推流耗时：p50 = %.2f ms | p99 = %.2f ms\n",
           percentile(all_push_ms_, 50.0), percentile(all_push_ms_, 99.0));
    printf("当前 RSS 内存：%.1f MB\n", current_rss_mb());
    printf("===============================================\n");
}

void StatsLogger::close() {
    if (fp_) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
}

double StatsLogger::current_rss_mb() {
    FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return 0.0;
    char line[256];
    double rss_mb = 0.0;
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strncmp(line, "VmRSS:", 6) == 0) {
            long kb = 0;
            if (std::sscanf(line + 6, "%ld", &kb) == 1) {
                rss_mb = kb / 1024.0;
            }
            break;
        }
    }
    std::fclose(f);
    return rss_mb;
}
