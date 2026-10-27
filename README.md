# Fcitx5 Android：多供应商语音识别与本地个性化 fork

这是基于 [Fcitx5 for Android（小企鹅输入法）](https://github.com/fcitx5-android/fcitx5-android) 的本地维护分支，不是上游官方发布仓库。保留 Fcitx5 输入法、主题、剪贴板和插件架构，在此基础上增加语音识别、离线热词和拼音个性化学习。

## 从哪里开始

| 你想做什么 | 文档 |
|---|---|
| 安装、配置语音、了解隐私与常见问题 | [使用与隐私说明](docs/usage-and-privacy.md) |
| 配环境、编译、测试、签名和交付 | [开发与发布指南](docs/development.md) |
| 找源码、理解数据流和维护边界 | [架构与维护地图](docs/architecture.md) |
| 修改本项目时的约定 | [AGENTS.md](AGENTS.md) |

## 本分支功能

- **三种语音识别**：小米 MiMo、腾讯混元 HTTP、腾讯云实时 WebSocket。需自行配置对应供应商凭据、网络和可用额度；不是免费的离线识别。
- **录音操作**：长按空格或工具栏语音按钮启动；录音中再次触摸输入法区域结束。HTTP 停录后识别；实时模式可预览草稿并提交稳定句。
- **离线热词**：光模块行业词与网络热词随 APK 提供，通过拼音自定义短语合并；保留用户增删改。这些词库不是 ASR 请求的热词参数。
- **本地拼音个性化**：显式改选影响后续候选，有限上下文辅助，偏好单独保存；密码/敏感字段受拼音学习保护，不等于 ASR 自动禁用。
- **符号常用区**：按真实点击与时间衰减排序，支持隐藏/恢复，可调整衰减周期。

## 项目身份与边界

- 唯一开发源码：`C:/Users/jch/fcitx/project`（本目录）；`../deliveries` 放交付物，`../history` 与 `../evidence` 是历史/验证材料，不是开发副本。
- Android 最低 API 23（Android 6.0），compile/target API 36。ABI 配置支持 armeabi-v7a、arm64-v8a、x86、x86_64；本机常用 arm64，其他 ABI 需各自验证。
- 正式包名：`org.fcitx.fcitx5.android`；Debug：`org.fcitx.fcitx5.android.debug`。两者不能互相覆盖安装。
- 当前工作树基础版本：`0.0.10`，`baseVersionCode=21`，arm64 安装版本码 `212`。以后以 [Versions.kt](build-logic/convention/src/main/kotlin/Versions.kt) 为准，不以旧文档或文件名判断版本。
- 本地正式版签名与上游签名不同；能否覆盖安装必须核对**包名和证书指纹**。不同签名卸载重装会丢失应用数据，应先备份。

## 设计记录与维护约定

现有 [拼音个性化计划](docs/pinyin-personalization-plan.md) 和 [网络热词计划](docs/plans/2026-08-24-1508-feat-internet-hotword-dictionary-plan.md) 是设计记录，不是完成清单。工作区根 README 的旧版本数字、旧维护材料里的签名身份或 Git 哈希版本规则，不能覆盖当前源码和 [AGENTS.md](AGENTS.md)。

仓库许可证见 [LICENSE](LICENSE)（LGPL 2.1）；原生组件、插件及第三方依赖还应分别遵守各自许可证和文件头声明。下方保留上游资料以便参考。

## 上游下载（不是本 fork 的安装包）

以下下载链接和签名说明属于上游；从这些渠道安装，不会获得本分支的全部新增功能，也不能假定能覆盖本地正式包。

[<img src="https://github.com/rubenpgrady/get-it-on-github/raw/refs/heads/main/get-it-on-github.png" alt="Git it on GitHub" width="207" height="80">](https://github.com/fcitx5-android/fcitx5-android/releases/latest)
[<img src="https://fdroid.gitlab.io/artwork/badge/get-it-on.png" alt="Get it on F-Droid" width="207" height="80">](https://f-droid.org/packages/org.fcitx.fcitx5.android)
[<img alt="Get it on Google Play" src="https://play.google.com/intl/en_us/badges/static/images/badges/en_badge_web_generic.png" width="207" height="80">](https://play.google.com/store/apps/details?id=org.fcitx.fcitx5.android)

You can also download the **latest CI build** on our Jeninks server: [![build status](https://img.shields.io/jenkins/build.svg?jobUrl=https://jenkins.fcitx-im.org/job/android/job/fcitx5-android/)](https://jenkins.fcitx-im.org/job/android/job/fcitx5-android/)

> [!NOTE]
> APKs downloaded from GitHub Release/F-Droid/Jenkins have the same signature, which means they're compatible when upgrading, but Google Play's do not.
> <details>
> <summary>(click here for detailed signature info)</summary>
> <ul>
> <li>Package Name: <code>org.fcitx.fcitx5.android</code></li>
> <li>Certificate SHA-256 fingerprint:</li>
> <ul>
> <li>GitHub Release/Jenkins/F-Droid</li>
> <code>E4:DB:1E:9E:DF:F1:36:29:D0:7D:E4:BB:F8:16:5F:E9:BD:85:57:AB:55:09:26:72:DA:8E:40:DB:E4:84:EC:D7</code>
> <li>Google Play</li>
> <code>06:53:6F:F6:E8:76:C0:14:E1:4B:44:6F:61:FA:2B:80:9E:06:67:39:A1:D1:17:0D:0A:7A:89:88:4C:48:00:33</code>
> </ul>
> </ul>
> </details>

In case you want Fcitx5 on other platforms: [macOS](https://github.com/fcitx-contrib/fcitx5-macos), [iOS](https://github.com/fcitx-contrib/fcitx5-ios), [HarmonyOS](https://github.com/fcitx-contrib/fcitx5-harmony), [ChromeOS](https://github.com/fcitx-contrib/fcitx5-chrome), [Windows](https://github.com/fcitx-contrib/fcitx5-windows); or [try Fcitx5 in the browser](https://fcitx-contrib.github.io/online/index.html)

## 上游项目功能参考（Project status）

### Supported Languages

- English (with spell check)
- Chinese
  - Pinyin, Shuangpin, Wubi, Cangjie and custom tables (built-in, powered by [fcitx5-chinese-addons](https://github.com/fcitx/fcitx5-chinese-addons))
  - Zhuyin/Bopomofo (via [Chewing Plugin](./plugin/chewing))
  - Jyutping (via [Jyutping Plugin](./plugin/jyutping/), powered by [libime-jyutping](https://github.com/fcitx/libime-jyutping))
- Vietnamese (via [UniKey Plugin](./plugin/unikey), supports Telex, VNI and VIQR)
- Japanese (via [Anthy Plugin](./plugin/anthy))
- Korean (via [Hangul Plugin](./plugin/hangul))
- Sinhala (via [Sayura Plugin](./plugin/sayura))
- Thai (via [Thai Plugin](./plugin/thai))
- Generic (via [RIME Plugin](./plugin/rime), supports importing custom schemas)

### Implemented Features

- Virtual Keyboard (layout not customizable yet)
- Expandable candidate view
- Clipboard management (plain text only)
- Theming (custom color scheme, background image and dynamic color aka monet color after Android 12)
- Popup preview on key press
- Long press popup keyboard for convenient symbol input
- Symbol and Emoji picker
- Plugin System for loading addons from other installed apk
- Floating candidates panel when using physical keyboard

### Planned Features

- Customizable keyboard layout
- More input methods (via plugin)

## Screenshots

|拼音, Material Light theme, key border enabled|自然码双拼, Pixel Dark theme, key border disabled|
|:-:|:-:|
|<img src="https://github.com/fcitx5-android/fcitx5-android/assets/13914967/bd429247-62d9-4c78-bab8-70ef3ce47588" width="360px">|<img src="https://github.com/fcitx5-android/fcitx5-android/assets/13914967/3ae969c1-7ed0-4f92-a5df-19dc8c90a8c3" width="360px">|

|Emoji picker, Pixel Light theme, key border enabled|Symbol picker, Material Dark theme, key border disabled|
|:-:|:-:|
|<img src="https://user-images.githubusercontent.com/13914967/202181845-6a5f6bb2-a877-468c-851a-fd7e66e64ed4.png" width="360px">|<img src="https://user-images.githubusercontent.com/13914967/202181861-dd253439-1d5e-4f5f-9535-934f28796a6b.png" width="360px">|

## 上游社区（Get involved）

Trello kanban: https://trello.com/b/gftk6ZdV/kanban

Matrix Room: https://matrix.to/#/#fcitx5-android:mozilla.org

Discuss on Telegram: [@fcitx5_android_group](https://t.me/fcitx5_android_group) ([@fcitx5_android](https://t.me/fcitx5_android) originally)

## 本地版本管理与默认授权

- 当前工作树版本名为 `0.0.10`，统一在 `build-logic/convention/src/main/kotlin/Versions.kt` 中维护 `baseVersionName` 和 `baseVersionCode`；默认 APK 版本名取该值，不再使用 Git 提交号。
- 每批新的源码改动都必须自行更新版本号，默认递增补丁号（例如 `0.0.1` → `0.0.2`），并同步递增 `baseVersionCode`，保证同一 ABI 的安装版本码持续增加。一次任务涉及多个源码文件时统一升版一次；仅文档修改或无源码变更的重复打包不要求升版。
- 用户已默认授权每次版本号更新，无需再次征求授权；若用户当次明确指定版本名，以该要求为准，但安装版本码仍须递增。
- 正式打包沿用最近交付正式版的既有签名，不生成或替换签名密钥，不将签名凭据写入源码或日志。当前签名标识见 `../release-signing/arm64-release-20261007-093350/SIGNING-IDENTITY.txt`。

## Build

### Dependencies

- On this Windows workspace, Gradle is run with JDK 21. The source Java target in `Versions.kt` is separate from the Gradle runtime JDK.
- Android SDK Platform 36 & Build-Tools 36.1.0.
- Android NDK (Side by side) 28.0.13004108 & CMake 3.31.6 (including Ninja). Install SDK components using Android Studio's SDK Manager or `sdkmanager`.
- [KDE/extra-cmake-modules](https://github.com/KDE/extra-cmake-modules) (**ECM**, required by the native build). The `ECM_DIR` environment variable must point to the directory containing `ECMConfig.cmake` if ECM is not in the default system location.
- GNU Gettext >= 0.20 (for `msgfmt` binary; or install `appstream` if you really have to use gettext <= 0.19.)

Default Android tool versions are recorded in [Versions.kt](build-logic/convention/src/main/kotlin/Versions.kt); build overrides may select different versions.

### Local Windows debug build

The current workspace is `C:/Users/jch/fcitx`, and this source checkout is its `project` directory. Existing dependencies are available at:

- JDK: `C:/DevTools/jdk-21`
- Android SDK: `C:/Android/Sdk`
- ECM config: `../tools/ecm/share/ECM/cmake/ECMConfig.cmake`
- Gettext executables: `../tools/gettext/bin/`

From Bash / Git Bash:

```bash
cd 'C:/Users/jch/fcitx/project'
export JAVA_HOME='C:/DevTools/jdk-21'
export ANDROID_HOME='C:/Android/Sdk'
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export ECM_DIR='C:/Users/jch/fcitx/tools/ecm/share/ECM/cmake'
export PATH="/c/Users/jch/fcitx/tools/gettext/bin:$PATH"
./gradlew :app:assembleDebug -PbuildABI=arm64-v8a --offline --console=plain
```

`--offline` requires dependencies already present in the Gradle cache. Output is under `app/build/outputs/apk/debug/`; read `output-metadata.json` for the actual APK filename. The debug application ID is `org.fcitx.fcitx5.android.debug`.

The arm64-v8a debug build and APK signature verification succeeded on 2026-10-03. Packaging is not a substitute for testing realtime ASR and microphone echo suppression on a phone. See the [workspace README](../README.md) for local environment details.

### How to set up development environment

以下克隆命令是**上游参考**，不会包含本 fork 的改动。维护本项目应使用当前 `project` 仓库或其完整备份；换机方法、子模块风险和本地构建流程见 [开发与发布指南](docs/development.md)。

<details>
<summary>Prerequisites for Windows</summary>

- Enable [Developer Mode](https://learn.microsoft.com/en-us/windows/apps/get-started/enable-your-device-for-development) so that symlinks can be created without administrator privilege.

- Enable symlink support for `git`:

    ```shell
    git config --global core.symlinks true
    ```

</details>

First, clone this repository and fetch all submodules:

```shell
git clone git@github.com:fcitx5-android/fcitx5-android.git
git submodule update --init --recursive
```

Install `extra-cmake-modules` and `gettext` with your system package manager:

```shell
# For Arch Linux (Arch has gettext in it's base meta package)
sudo pacman -S extra-cmake-modules

# For Debian/Ubuntu
sudo apt install extra-cmake-modules gettext

# For macOS
brew install extra-cmake-modules gettext

# For Windows, install MSYS2 and execute in its shell (UCRT64)
pacman -S mingw-w64-ucrt-x86_64-extra-cmake-modules mingw-w64-ucrt-x86_64-gettext
# then add C:\msys64\ucrt64\bin to PATH
```

Install Android SDK Platform, Android SDK Build-Tools, Android NDK and cmake via SDK Manager in Android Studio:

<details>
<summary>Detailed steps (screenshots)</summary>

**Note:** These screenshots are for references and the versions in them may be out of date.
The current recommended versions are recorded in [Versions.kt](build-logic/convention/src/main/kotlin/Versions.kt) file.

![Open SDK Manager](https://user-images.githubusercontent.com/13914967/202184493-3ee1546b-0a83-4cc9-9e41-d20b0904a0cf.png)

![Install SDK Platform](https://user-images.githubusercontent.com/13914967/202184534-340a9e7c-7c42-49bd-9cf5-1ec9dcafcf32.png)

![Install SDK Build-Tools](https://user-images.githubusercontent.com/13914967/202185945-0c7a9f39-1fcc-4018-9c81-b3d2bf1c2d3f.png)

![Install NDK](https://user-images.githubusercontent.com/13914967/202185601-0cf877ea-e148-4b88-bd2f-70533189b3d4.png)

![Install CMake](https://user-images.githubusercontent.com/13914967/202184655-3c1ab47c-432f-4bd7-a508-92096482de50.png)

</details>

### Trouble-shooting

- CMake cannot find `ECMConfig.cmake` / `ecm-config.cmake`.

    ECM is required by the native libraries. On Windows, `FindECM.cmake` defaults to `C:/msys64/ucrt64/share/ECM/cmake` unless `ECM_DIR` is set in the build environment. For this workspace, use `ECM_DIR=C:/Users/jch/fcitx/tools/ecm/share/ECM/cmake`; the file already exists there, so reinstalling ECM is not necessary. Kotlin-only compilation may pass without exercising this dependency; `assembleDebug` also builds/packages native libraries.

- Android Studio indexing takes forever to complete and cosumes a lot of memory.

    Switch to "Project" view in the "Project" tool window (namely the file tree side bar), right click `lib/fcitx5/src/main/cpp/prebuilt` directory, then select "Mark Directory as > Excluded". You may also need to restart the IDE to interrupt ongoing indexing process.

- Gradle error: "No variants found for ':app'. Check build files to ensure at least one variant exists." or "[CXX1210] <whatever>/CMakeLists.txt debug|arm64-v8a : No compatible library found"

    Examine if there are environment variables set such as `_JAVA_OPTIONS` or `JAVA_TOOL_OPTIONS`. You might want to clear them (maybe in the startup script `studio.sh` of Android Studio), as some gradle plugin treats anything in stderr as errors and aborts.

## Nix

Appropriate Android SDK with NDK is available in the development shell.  The `gradlew` should work out-of-the-box, so you can install the app to your phone with `./gradlew installDebug` after applying the patch mentioned above. For development, you may want to install the unstable version of Android Studio, and point the project SDK path to `$ANDROID_SDK_ROOT` defined in the shell. Notice that Android Studio may generate wrong `local.properties` which sets the SDK location to `~/Android/SDK` (installed by SDK Manager). In such case, you need specify `sdk.dir` as the project SDK in that file manually, in case Android Studio sticks to the wrong global SDK.
