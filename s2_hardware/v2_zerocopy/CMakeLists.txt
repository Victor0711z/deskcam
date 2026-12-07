# =============================================================
# CMakeLists.txt — S2 硬件版本 V2（纯 DMA-BUF 零拷贝）
#
# 用法（在 s2_hardware/v2_zerocopy 目录下）：
#   cmake -B build
#   cmake --build build
# =============================================================

cmake_minimum_required(VERSION 3.16)
project(deskcam_s2_v2_zerocopy LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MPP      REQUIRED IMPORTED_TARGET rockchip_mpp)
pkg_check_modules(AVFORMAT REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)

add_executable(cam_s2_v2
    main.cpp
    v4l2_capture.cpp
    rk/mpp_decoder.cpp
    rk/mpp_encoder.cpp
    rtsp_pusher.cpp
    stats_logger.cpp
)

target_compile_options(cam_s2_v2 PRIVATE -O2 -Wall -Wextra)

target_link_libraries(cam_s2_v2 PRIVATE
    PkgConfig::MPP
    PkgConfig::AVFORMAT
    pthread
)
