# 上游来源与本地改动

## Android 输入法

- 来源：[fcitx5-android/fcitx5-android](https://github.com/fcitx5-android/fcitx5-android)。
- 项目名称：Fcitx5 for Android／小企鹅输入法。
- 根许可证：[LGPL v2.1](LICENSE)；源码文件头指定 LGPL-2.1-or-later 的部分继续保留原声明。
- 本仓库独立保存代码，GitHub 页面未使用 fork 网络关系；代码来源和原版权继续适用。

本地改动记录截至 [499c400b2b7a89514f6dd48caad55f1d1da8b722](https://github.com/ani13-teach/PenguType/commit/499c400b2b7a89514f6dd48caad55f1d1da8b722)，改动日期与作者保留在提交历史中。

## 修改范围

- `app/.../asr/`：MiMo、混元 HTTP、腾讯云实时语音会话与接口。
- 输入、设置与资源：录音入口、离线热词和常用符号。
- `lib/fcitx5-chinese-addons/` 与 `lib/libime/`：拼音学习、偏好排序、拼写共享与撤销。
- `build-logic/`：本分支版本、ABI、签名和构建约定。

本仓库未记录统一的首次导入提交，维护时通过各组件保留的源码和 Git 记录定位，不把上游最新版本当成本分支基线。

## 原生组件与依赖

[.gitmodules](.gitmodules) 保存 Fcitx5、libime、中文插件、其他输入法插件及资源的来源地址。部分原生源码已直接纳入主仓库，并包含本地修改；主仓库记录优先于历史子模块路径说明。只有实际 gitlink 路径由 `git submodule update` 初始化。

KenLM 通过嵌套路径的 gitlink 固定提交。预编译库、Unicode 数据、插件及 Rime 词库等使用各自附带的许可证，根 LGPL 不替换这些授权。

分发本分支 APK 时提供相应源码、构建说明和许可文件。保持本分支与上游的下载、签名及问题反馈入口分开。
