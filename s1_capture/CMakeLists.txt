# =============================================================
# CMakeLists.txt — 告诉 CMake 怎么把这几个 .cpp 编成可执行程序 cam
#
# 用法（在 s1_capture 目录下）：
#   cmake -B build          # 在 build/ 目录生成 Makefile（施工单）
#   cmake --build build     # 调用 Make 和 g++ 编译出 build/cam
# =============================================================

cmake_minimum_required(VERSION 3.16)
project(deskcam_s1 LANGUAGES CXX)

# 指定使用 C++17 标准
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 把 4 个 .cpp 分别编成 .o，再链接拼成一个程序：build/cam
# （.h 头文件会被 .cpp 通过 #include 引入，不用列在这里）
add_executable(cam
    main.cpp
    v4l2_capture.cpp
    http_mjpeg.cpp
    csv_logger.cpp
)

# 给 g++ 加上优化和警告选项（和之前手敲 g++ -O2 -Wall 一样）
target_compile_options(cam PRIVATE -O2 -Wall -Wextra)
