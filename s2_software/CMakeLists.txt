# =============================================================
# CMakeLists.txt — S2 软件版本（s2-v0）编译说明书
#
# 用法（在 s2_software 目录下）：
#   cmake -B build
#   cmake --build build
# =============================================================

cmake_minimum_required(VERSION 3.16)
project(deskcam_s2_software LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 通过 pkg-config 自动查找 S2 软件版需要的 3 个第三方库
find_package(PkgConfig REQUIRED)
pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg)
pkg_check_modules(X264      REQUIRED IMPORTED_TARGET x264)
pkg_check_modules(AVFORMAT  REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil)

add_executable(cam_s2_sw
    main.cpp
    v4l2_capture.cpp
    cpu_decoder.cpp
    x264_encoder.cpp
    rtsp_pusher.cpp
    stats_logger.cpp
)

target_compile_options(cam_s2_sw PRIVATE -O2 -Wall -Wextra)

target_link_libraries(cam_s2_sw PRIVATE
    PkgConfig::TURBOJPEG
    PkgConfig::X264
    PkgConfig::AVFORMAT
)
