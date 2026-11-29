# S1 第 1 步：存 10 张 jpg

## 编译和运行

```bash
cd ~/Desktop/deskcam/s1_capture/step1_save_jpg
make            # 编译，生成 cam
./cam           # 运行，生成 frame_00.jpg ~ frame_09.jpg
make clean      # 删掉 cam 和 jpg
```

如果打不开摄像头：

```bash
v4l2-ctl --list-devices      # 找到 C270 对应的 /dev/videoX
./cam /dev/videoX
```

## 怎么算成功

1. 8 个步骤都打印出来，没有报错
2. 生成 10 个 jpg，每个几十到一百多 KB
3. 用图片查看器能打开，是摄像头的画面
4. 帧间隔大约 33 ms（= 30 fps）。如果是 66 ms 左右，说明光线太暗，摄像头自动降到了 15 fps，可以试试：
   ```bash
   v4l2-ctl -d /dev/videoX -l                         # 看有哪些控件
   v4l2-ctl -d /dev/videoX -c exposure_auto_priority=0   # 名字以上面为准
   ```

注意：前一两帧可能偏暗或间隔不准，这是摄像头刚启动，正常。

## 这一步学什么

- fd：`open` 得到摄像头的编号
- ioctl：给摄像头下命令（设格式、申请缓冲区、开始/停止）
- mmap：和驱动共用一块内存
- QBUF / DQBUF：4 个缓冲区来回转

## 可以自己试的小练习

- 把 `BUFFER_NUM` 改成 1 或 2，看帧间隔有没有变化
- 把 `FRAME_COUNT` 改成 100，看看帧间隔稳不稳定
- 在写文件前后各取一次时间，看写一个文件要多久
