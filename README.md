# deskcam — RK3588 离线 AI 桌面摄像头

Orange Pi 5 Plus（RK3588）+ 罗技 C270。PRD 在 `docs/`。

## 项目怎么管理

**一个阶段一个文件夹，代码一直在这个文件夹里改，先后顺序用 Git 管理。**

| 东西 | 怎么管理 |
|---|---|
| **S0–S8**（阶段） | 每个阶段一个文件夹：`s1_capture/`、`s2_codec/` …… 做到哪个阶段再建哪个 |
| **step**（阶段里的小步骤） | 不建新文件夹。在同一个文件夹里改代码，每完成一步就 commit，再打一个标签，比如 `s1-1`、`s1-2` |
| **V0–V3**（S2 的对照版本） | 同一份代码，用配置开关切换。每个版本完成时打标签，比如 `s2-v0` |
| **实验数据** | 放 `results/`，按 `阶段/步骤或版本/时间` 命名，见 `results/README.md` |

想看以前某一步的代码：

```bash
git tag                          # 列出所有标签
git show s1-1:s1_capture/main.cpp   # 只看那一步的某个文件
git diff s1-1 s1-2       # 看两步之间改了什么
git checkout s1-1            # 整个切回那一步（看完用 git checkout main 回来）
```

## 目录

```
deskcam/
├── README.md          ← 你正在看的文件
├── .gitignore         ← 编译出来的程序、图片、视频不进 Git
├── docs/              ← PRD、env.md、性能报告
├── results/           ← 实验数据
├── s0_env/            ← S0 环境记录
└── s1_capture/        ← S1 视频采集与显示
    ├── README.md      ← 编译运行方法、步骤表、验收标准
    └── main.cpp       ← 代码，一直在这里改
```

## 阶段文件夹命名（做到哪个阶段再建）

| 阶段 | 文件夹 | PRD 名称 |
|---|---|---|
| S0 | `s0_env/` | 环境搭建与硬件验证 |
| S1 | `s1_capture/` | 视频采集与显示 |
| S2 | `s2_codec/` | 视频编解码与传输 |
| S3 | `s3_crop/` | 裁剪与缩放 |
| S4 | `s4_detect/` | 人脸检测 |
| S5 | `s5_track/` | 多目标跟踪 |
| S6 | `s6_follow/` | 数字跟随 |
| S7 | `s7_service/` | 流水线优化与服务化 |
| S8 | `s8_advanced/` | 进阶 |

## 进度

- [ ] S0 环境搭建（大部分已完成，待整理成 `docs/env.md`）
- [ ] S1 视频采集与显示 ← **现在在这里**
- [ ] S2 硬件编解码与推流（GStreamer 参考线已在 `~/Desktop/video/` 做过，之后可以搬进来）
- [ ] S3 – S8

## 每完成一步要做的

```bash
git add .
git commit -m "S1-2：浏览器实时显示画面"
git tag s1-2
git push && git push --tags
```
