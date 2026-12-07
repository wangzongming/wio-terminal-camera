[English](CONTRIBUTING.md) · 简体中文

# 贡献

欢迎更多开发者一起做。每个版本各自独立，两个版本都属于本仓库。只改你正在做的那个版本。v2 是扩展板和热敏打印，仍在开发中，与 v1 分开维护。

## 改哪里

| 路径 | 内容 |
| --- | --- |
| `wio terminal/sketch-v0001.ino` | 界面、按键、相册、SD、与 S3 的通信 |
| `xiao esp32s3 sense/sketch-v0001.ino` | 摄像头、热点、预览/拍照、手机网页 |
| `3d_files/相机v1.0.step` | 外壳。改结构时同步更新 `imgs/` |

协议（端口、命令字 `F` / `P` / `U`、分片大小）两边一起改。

## 提交前

按 [README](README.zh_CN.md#编译与烧录) 的「编译与烧录」编过再提。不要提交 `*.bin`、`compile-result-*.json`、`flash-*.html`、`serial-debug-*.html`、`.DS_Store`。

见 [基于以下平台开发](README.zh_CN.md#基于以下平台开发)。

## 怎么提

1. Fork 后从主分支拉功能分支。
2. 提交说明写清改了哪个版本、哪边、怎么验证。
3. 开 Pull Request。固件、硬件说明、外壳、文档都可以提。
