# 开发与发布指南

[返回项目说明](../README.md) · [使用与隐私](usage-and-privacy.md) · [源码地图](architecture.md)

维护约定以 [AGENTS.md](../AGENTS.md) 为准。

## 1. 开工检查与换机

```bash
cd 'C:/Users/jch/fcitx/project'
git status --short
git rev-parse --abbrev-ref HEAD
git rev-parse HEAD
```

- 保留现有已修改/未跟踪文件，不执行清理、强制重置或覆盖源码。`.agent-backups` 只作历史参照。
- 换机使用本 fork 的完整源码备份或对应仓库，保留 `.git` 与本地 native 修改；README 中的上游克隆命令不会带来本 fork 功能。
- 根 `.gitmodules` 中的 KenLM 子模块锁定在提交 `4cb443e60b7bf2c0ddf3c745378f76cb59e254e5`，路径为 `lib/libime/src/main/cpp/libime/src/libime/core/kenlm`。干净的新克隆中执行 `git submodule update --init --recursive` 还原依赖；其余已随主仓库管理的原生源码以主仓库记录为准。**当前工作区已有本地修改时先核查，不盲目更新依赖或覆盖嵌套源码**。
- 密钥与凭据独立、安全备份；不和源码一起提交或上传。构建缓存、输出、SDK 路径不是源码。

## 2. 工具链与环境

默认值来源：[Versions.kt](../build-logic/convention/src/main/kotlin/Versions.kt)、[Wrapper 配置](../gradle/wrapper/gradle-wrapper.properties)。

| 工具/配置 | 当前值 |
|---|---|
| Gradle Wrapper | 9.6.1（使用仓库 wrapper，不依赖系统 Gradle） |
| 本机 Gradle 运行 JDK | 21，`C:/DevTools/jdk-21` |
| Java 源码目标 | 11（不等同于运行 Gradle 的 JDK） |
| Android SDK | `C:/Android/Sdk`，compile/target 36，min 23 |
| Build Tools / NDK / CMake | 36.1.0 / 28.0.13004108 / 3.31.6（含 Ninja） |
| ECM | `../tools/ecm/share/ECM/cmake/ECMConfig.cmake` |
| Gettext | >= 0.20，本机 `../tools/gettext/bin` |

以下命令面向本机 Git Bash；换机应替换路径。

```bash
cd 'C:/Users/jch/fcitx/project'
export JAVA_HOME='C:/DevTools/jdk-21'
export ANDROID_HOME='C:/Android/Sdk'
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export ECM_DIR='C:/Users/jch/fcitx/tools/ecm/share/ECM/cmake'
export PATH="/c/DevTools/jdk-21/bin:/c/Users/jch/fcitx/tools/gettext/bin:$PATH"
java -version
./gradlew.bat --version
```

可通过 Android Studio SDK Manager 安装工具链，确认 SDK Platform、NDK、CMake 和 Build Tools 的版本齐全。Windows 上涉及符号链接的新克隆应启用开发者模式和 Git symlink 支持，详情见 README 上游环境部分。

若 SDK 定位失败，在仓库根创建/修正被忽略的 `local.properties`：

```properties
sdk.dir=C:/Android/Sdk
```

`environment/env.ps1` 与 `check-environment.ps1` 属于工作区外环境脚本，已有说明记录其包含旧机路径；不能未经核对直接当成本机有效配置。本指南使用独立环境变量，不修改这些脚本。

## 3. 编译、测试与出包

```bash
# 快速 Kotlin 编译（不生成 APK，不验证 native 行为）
./gradlew.bat :app:compileDebugKotlin --no-daemon --console=plain

# 本地 JVM 测试
./gradlew.bat :app:testDebugUnitTest --no-daemon --console=plain

# arm64 Debug：完整源码编译
unset FCITX_USE_PREBUILT_APK
BUILD_ABI=arm64-v8a ./gradlew.bat :app:assembleDebug --no-daemon --console=plain

# 快速 Debug：仅在预编译 JNI 和生成资源已准备好且可信时使用
FCITX_USE_PREBUILT_APK=1 BUILD_ABI=arm64-v8a \
  ./gradlew.bat :app:assembleDebug --no-daemon --console=plain
```

`FCITX_USE_PREBUILT_APK=1` 跳过 native/CMake 和组件资源生成任务，复用既有 JNI/资产。**修改 C/C++、JNI、CMake 或需要重新生成组件资源后，不能用快速模式证明修改已进包。** 新克隆缺少这些预生成内容时也不能直接使用该模式。默认源码模式会排除 `app/src/main/jniLibs` 的旧库，防止混用。

- ABI 由 `BUILD_ABI` / `-PbuildABI` 指定；arm64 只是常用交付目标，不代表其他 ABI 已验证。
- 有缓存时可加 `--offline`，首次构建或缺依赖时必须允许联网下载。
- Debug 输出：`app/build/outputs/apk/debug/`；Release：`app/build/outputs/apk/release/`。具体文件名以同目录 `output-metadata.json` 为准，不从历史命名猜测。
- JVM 报告通常在 `app/build/reports/tests/testDebugUnitTest/`，XML 在 `app/build/test-results/testDebugUnitTest/`。旧报告不能当作本次运行结果。

### 验证阶梯

| 改动 | 至少验证 |
|---|---|
| 文档 | 路径/链接、配置对照、`git diff --check`；无需升版或打包 |
| Kotlin、设置、资源 | Kotlin 编译、相关 JVM 测试；UI 行为补设备验证 |
| 热词模板与合并 | 模板语法/覆盖、首次合并/升级/删除保留测试；APK 资产与设备候选检查 |
| 拼音 native/JNI | 独立偏好测试及相关 native 测试、完整源码 APK 构建、设备/模拟器集成验证 |
| 语音协议与编辑器 | 协议/分帧/草稿/历史测试；实际供应商识别及多个编辑器验证 |
| 正式交付 | Release 构建、签名/包名/版本/ABI/SHA-256 核对，记录未验证项 |

独立 C++17 偏好测试见 [PreferenceStore 测试说明](../lib/fcitx5-chinese-addons/src/main/cpp/fcitx5-chinese-addons/test/personalization/README.md)。主机测试使用 C++17 且警告视为错误，覆盖主动/默认弱信号、快速响应、拼写频率共享、固定槽位碰撞、有界淘汰、组合阈值、撤销、v1/v2/v3 与重载排名。真实可见候选闭环在 `test/testpinyin.cpp`，选择快照与 cancel 在 libime 的 `test/testpinyincontext.cpp`。

设备测试在专用测试设备/模拟器上执行，不清空用户正式应用数据；Instrumentation 本身可能操作测试应用状态。

```bash
# 先只查看设备列表；不要假定固定序列号仍可用
"$ANDROID_HOME/platform-tools/adb.exe" devices
# 准备好专用设备及匹配 ABI 后运行（明确选择目标设备）
./gradlew.bat :app:connectedDebugAndroidTest --no-daemon --console=plain
```

编译通过不等于测试通过，测试通过不等于供应商接口、预编辑兼容性或回声消除已真机验收。未执行的检查必须标记“未验证”，不能填写旧通过数。

## 4. 版本管理

- 每批功能源码改动在 `Versions.kt` 统一递增 `baseVersionName` 和 `baseVersionCode`，一次任务升版一次；仅文档修改或重复打包不升版。
- APK 默认版本名取 `baseVersionName`，不取 Git 短哈希。`BUILD_VERSION_NAME` / `buildVersionName` 可覆盖，日常发布不要随意覆盖既定版本。
- 安装版本码 = `baseVersionCode * 10 + ABI ID`：armeabi-v7a=1、arm64-v8a=2、x86=3、x86_64=4。当前版本 `0.0.13`、基础码 24 的 arm64 为 242。
- Git 提交和工作树状态另行记录；含未提交改动的构建不等于该提交的干净源码产物。

## 5. 正式签名与构建

当前项目约定的签名身份记录：
`../release-signing/arm64-release-20261007-093350/SIGNING-IDENTITY.txt`。

其中证书 SHA-256 为：
`6c0177f13a12d0b661e63a2a2d211860645be62af636c9f9ed9e6f29f99cd314`。

这与较早 MiMo 交付包及上游证书不同，**不是所有历史包都能原地升级**。发布前还要用最近实际交付 APK 验证该身份，不能仅凭旧说明。沿用已有密钥，不新建或替换。

签名由 `build-logic/convention/src/main/kotlin/ProjectExtensions.kt` 和 `AndroidAppConventionPlugin.kt` 接线，不是直接写死在 `app/build.gradle.kts`。

| 环境变量 | Gradle 属性 | 用途 |
|---|---|---|
| `SIGN_KEY_FILE` | `signKeyFile` | 已有密钥库文件路径 |
| `SIGN_KEY_PWD` | `signKeyPwd` | 密钥库与 key 口令 |
| `SIGN_KEY_ALIAS` | `signKeyAlias` | 已有别名 |
| `SIGN_KEY_BASE64` | `signKeyBase64` | Base64 密钥库备选，不是必需 |

环境变量优先于 Gradle 属性。先取存在的密钥文件，再尝试 Base64；没有可用密钥返回空签名配置，不能声称 Release 已签名。密钥存在但口令/别名缺失也不能保证成功。

通过安全的本地流程把已有凭据注入当前进程，**不回显、不用带明文口令的命令行参数、不读取凭据到公开日志**，之后执行：

```bash
unset FCITX_USE_PREBUILT_APK
BUILD_ABI=arm64-v8a ./gradlew.bat :app:assembleRelease --no-daemon --console=plain
```

`.gitignore` 未保证所有密钥扩展名都被忽略；“文件没显示在 Git 中”不是安全措施，密钥/凭据必须留在源码目录之外。使用 Base64 签名还会在构建目录生成临时密钥，不分享未经检查的构建目录。

## 6. 交付核验

对实际 APK 指定路径，先检查签名，再核对内容和哈希：

```bash
APK='C:/path/to/actual-release.apk' # 替换为真实产物路径
BT="$ANDROID_HOME/build-tools/36.1.0"
"$BT/apksigner.bat" verify --print-certs "$APK"
"$BT/apksigner.bat" verify -v "$APK"
"$BT/aapt2.exe" dump badging "$APK"
sha256sum "$APK"
```

确认：正式包名、期望版本码/名、目标 ABI、证书与最近交付包一致，以及 APK 确实包含修改后的库/模板。签名方案以 `verify -v` 实际输出为准，不抄历史结果。

仅在明确要求交付/归档时写 `../deliveries`；同时保存对应 `README*.txt` 与 `SHA256*.txt`，写明：

1. APK 文件名、包名、版本、ABI、SHA-256、证书 SHA-256。
2. Git 提交与未提交源码范围、完整 native 或预编译模式。
3. 实际执行命令、退出码、测试结果和设备/供应商验证情况。
4. 未验证项、升级限制、风险及回退方法（保留旧 APK，数据先备份）。

没有完成核验，不覆盖现有交付包。

## 7. 常见构建问题

| 错误/现象 | 处理方向 |
|---|---|
| SDK 不存在 | 检查环境变量与被忽略的 `local.properties` |
| 找不到 ECM | `ECM_DIR` 必须直接指向含 `ECMConfig.cmake` 的目录，不是 ECM 根目录 |
| 找不到 msgfmt/msgmerge | 把 Gettext `bin` 加入当前进程 PATH |
| offline 缺依赖 | 去掉 `--offline`，使用可联网环境补齐缓存 |
| native 改动没进包 | 检查快速构建开关，改用完整源码模式并核对 APK 中的库 |
| Release 未签名/安装失败 | 签名变量、密钥路径、别名、证书、包名和安装版本码 |
| IDE native 索引占用大 | 参考 README 的目录排除方法，不删除真实依赖源码 |
| Gradle native variant 异常 | 检查 `_JAVA_OPTIONS` / `JAVA_TOOL_OPTIONS` 等注入；保存真实错误，不把配置问题当作测试通过 |
