# results

实验数据放这里，按下面的方式命名：

```
results/<阶段>/<版本或步骤>/<日期_时间>/
例：results/s1/step3/20261130_2030/stats.csv
    results/s2/v0/20261205_1500/stats.csv
```

每次实验的文件夹里放：数据（CSV）、日志、当时用的配置、一句话说明（note.txt）。

大文件（视频、大量图片）不要放进 Git，`.gitignore` 已经排除了。
