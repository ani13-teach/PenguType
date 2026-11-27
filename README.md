# PenguType

基于 [Fcitx5 for Android（小企鹅输入法）](https://github.com/fcitx5-android/fcitx5-android) 的 Android 输入法分支，增加云端语音识别、本地拼音学习和常用符号排序。独立维护，沿用上游 [LGPL-2.1-or-later](LICENSE)；来源与改动见 [UPSTREAM.md](UPSTREAM.md)。

## 下载与使用

[本仓库 Releases](https://github.com/ani13-teach/PenguType/releases)提供已发布版本。安装后在 Android 系统设置中启用并选择输入法，详细操作见[使用与隐私](docs/usage-and-privacy.md)。

- **语音输入**：长按空格或点击语音按钮，选择 MiMo、混元 HTTP 或腾讯云实时识别；需要自己的供应商凭据和额度。
- **拼音学习**：根据主动选择调整候选，支持固定偏好和学习撤销。
- **热词**：随包短语与本地自定义短语合并，保留本人增删改。
- **符号常用区**：按实际点击和时间衰减排序，支持隐藏与恢复。
- 保留上游的输入法、主题、剪贴板和插件功能。

Android 6.0／API 23 及以上。正式包名仍为 `org.fcitx.fcitx5.android`，Debug 包名带 `.debug`；本分支与上游签名不同，换发行版前先备份数据并检查签名。

## 构建

使用仓库 Gradle Wrapper。工具链基准为 JDK 21、Android SDK 36、Build Tools 36.1.0、NDK 28.0.13004108、CMake 3.31.6、ECM 和 Gettext 0.20 及以上版本。

~~~sh
git clone https://github.com/ani13-teach/PenguType.git
cd PenguType
git submodule update --init --recursive
~~~

将 `JAVA_HOME`、`ANDROID_HOME` 和 `ECM_DIR` 指向本机环境，确保 `msgfmt` 可用。Windows 首次克隆涉及符号链接，需先准备系统与 Git 的符号链接支持。

~~~sh
BUILD_ABI=arm64-v8a ./gradlew :app:assembleDebug
./gradlew :app:testDebugUnitTest
~~~

Windows Git Bash 使用 `./gradlew.bat`，PowerShell 使用 `.\gradlew.bat` 并通过环境变量指定 ABI。完整构建、原生代码、签名和测试步骤见[开发与发布](docs/development.md)。版本与 ABI 配置见 [Versions.kt](build-logic/convention/src/main/kotlin/Versions.kt)。

## 数据与隐私

拼音学习和符号偏好保存在本机；语音识别会将录音发送给选定供应商。密码字段的拼音学习保护与语音开关分别工作，敏感输入时请主动关闭语音。

本地热词用于输入法候选，并非自动传入识别接口的语音热词。原生组件、插件与预编译依赖各自保留授权，详见 [UPSTREAM.md](UPSTREAM.md)。

## 开发与反馈

[源码地图](docs/architecture.md) · [协作约定](AGENTS.md)

本分支问题在[本仓库 Issues](https://github.com/ani13-teach/PenguType/issues)反馈，附应用版本、设备、供应商类型和脱敏复现信息。不要上传录音、输入内容、凭据或签名文件。

## 许可证

根项目采用 [GNU Lesser General Public License v2.1](LICENSE)，源码文件头指定 LGPL-2.1-or-later 的部分保留该版本选择。原生库、插件和随包资源继续遵守各自许可证；分发修改版时提供对应源码与构建说明，保留 Fcitx5 for Android 作者及其他贡献者的声明。
