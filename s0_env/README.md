# S0 环境记录

S0 的结果整理后写到 `docs/env.md`。PRD 里已经确认：

- Orange Pi 官方 Ubuntu 22.04，BSP 内核 6.1.99
- MPP 1.5.0、RGA 2.2.0、RKNPU 驱动 v0.9.8
- C270：720p30 只能用 MJPEG；YUYV 在 720p 只有 7.5 fps

常用检查命令：

```bash
v4l2-ctl --list-devices
v4l2-ctl -d /dev/videoX --list-formats-ext
dpkg -l | grep -E "mpp|rga|turbojpeg|x264|avformat"
```
