# 仓库级 Agent 工作指南

## 适用范围与入口

本指南适用于本仓库及其子目录。仓库是 Fcitx5 for Android 的本地维护分支，包含多供应商语音识别、离线热词、拼音个性化和符号常用区。

- 唯一开发源码与 Git 根目录：`C:/Users/jch/fcitx/project`。上一级 `fcitx` 是集中工作区，不是 Git 仓库。
- 开工先读 `AGENTS.md`，本指南补充执行流程，不替代其中的版本、签名和维护约定；冲突时以 `AGENTS.md` 为准。
- 项目入口：`README.md`；使用与隐私：`docs/usage-and-privacy.md`；构建与发布：`docs/development.md`；源码地图：`docs/architecture.md`。
- 配置和实现以当前工作树为准；旧文档中的版本数字、设计计划和历史测试不能代替当前源码或本次验证。

## 开工与变更边界

1. 在仓库根检查 `git status --short`、当前分支和提交，识别已有修改及未跟踪文件。
2. 先定位入口、调用链和已有测试，再做最小必要修改。保留用户改动；需要改到同一区域时先阅读差异，不覆盖或回退。
3. 不擅自执行 `git reset --hard`、`git clean`、批量恢复、提交、推送或发布；不为得到干净构建而删除用户文件。
4. `../history`、`.agent-backups` 和其他构建副本仅作参照，不作为实现位置。`build/`、`.gradle/`、`.cxx/` 和生成代码不作为源码真值。
5. 核查 `.gitmodules` 和本地修改后再处理子模块；不盲目递归更新依赖，不覆盖本地原生源码。
6. 不顺手重构无关模块、升级依赖或修改全局开发环境。安装依赖、迁移数据、调用收费接口和操作真实设备前，确认任务授权与影响范围。

## 源码导航

| 位置 | 职责 |
|---|---|
| `app/src/main/java/org/fcitx/fcitx5/android/` | Android 输入法、设置、语音和 UI |
| 包根下 `input/`、`core/`、`asr/` | 编辑器与键盘、原生接口与数据、语音会话与协议 |
| `app/src/main/cpp/` | JNI 与 Android 原生桥接 |
| `app/src/main/assets/` | 默认短语、热词与随包资源 |
| `lib/` | Fcitx5、libime、中文插件和公共库 |
| `plugin/` | 可选输入法插件 |
| `build-logic/convention/src/main/kotlin/` | 版本、构建、ABI 和签名逻辑 |
| `app/src/test/`、`app/src/androidTest/` | 本机 JVM 测试、设备集成测试 |

版本与工具链默认值读取 `build-logic/convention/src/main/kotlin/Versions.kt`；环境变量、ABI 和签名接线读取同目录的 `Utils.kt`、`ProjectExtensions.kt` 和约定插件。

## 实现约束

- 沿用相邻代码的风格、命名和模块边界；新增 UI 文字使用 Android 字符串资源，保留许可证与版权声明。
- 保持现有输入提交链路和线程边界。异步识别、候选及上下文回调必须校验会话与编辑器归属，不能把旧结果写入新输入框。
- 语音取消、停止和最终结果分别处理，避免稳定句重复提交；不随意把 HTTP 重试策略套到实时 WebSocket。
- 热词升级保留用户增删改，不恢复用户主动删除的默认项，不把本地拼音词库当作供应商语音热词。
- 拼音个性化保留手动固定优先级和密码/敏感字段保护；不将裸周围文本持久化。改动持久化格式时同时考虑旧数据读取、坏流拒绝和原子保存。
- 修改功能、模型、权限、数据保存或构建流程时，同步相关现有文档；不额外生成未要求的总结文档。

## 本机构建与测试

以下命令在仓库根使用 Git Bash 执行，环境变量仅作用于当前进程。换机时核对实际路径。

```bash
export JAVA_HOME='C:/DevTools/jdk-21'
export ANDROID_HOME='C:/Android/Sdk'
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export ECM_DIR='C:/Users/jch/fcitx/tools/ecm/share/ECM/cmake'
export PATH="/c/DevTools/jdk-21/bin:/c/Users/jch/fcitx/tools/gettext/bin:$PATH"

# Kotlin 编译
./gradlew.bat :app:compileDebugKotlin --no-daemon --console=plain

# 本地 JVM 测试
./gradlew.bat :app:testDebugUnitTest --no-daemon --console=plain

# arm64 完整源码 Debug APK
unset FCITX_USE_PREBUILT_APK
BUILD_ABI=arm64-v8a ./gradlew.bat :app:assembleDebug --no-daemon --console=plain
```

- 使用仓库 Gradle Wrapper；Gradle 运行 JDK 与源码 Java 目标版本是两件事。
- `ECM_DIR` 直接指向含 `ECMConfig.cmake` 的目录。不要未经核对使用 `../environment` 中的旧机脚本。
- 缓存齐全时可加 `--offline`，缺少缓存时不能把离线构建失败当成源码失败。
- `FCITX_USE_PREBUILT_APK=1` 会复用原生库和生成资源。改动 C/C++、JNI、CMake 或组件资源后，必须用完整源码模式验证，不能用预编译模式证明改动已进包。
- APK 位于 `app/build/outputs/apk/` 对应变体目录，文件名读取该目录的 `output-metadata.json`。

### 按改动选择验证

| 改动范围 | 验证要求 |
|---|---|
| 仅文档 | 检查路径、链接、配置一致性和 `git diff --check` |
| Kotlin、设置、资源 | Kotlin 编译及相关 JVM 测试；交互变化补设备验证 |
| 热词 | 模板与合并测试，覆盖首次导入、升级和用户删除保留 |
| 原生拼音、JNI | 相关原生测试、完整源码 APK 和设备集成验证 |
| 语音 | 协议、分帧、取消、草稿及编辑器归属测试；实际识别按授权验证 |
| 正式 APK | Release 构建及签名、包名、版本、ABI、SHA-256 核对 |

原生偏好主机测试入口：`lib/fcitx5-chinese-addons/src/main/cpp/fcitx5-chinese-addons/test/personalization/README.md`。更多测试入口见 `docs/architecture.md`。

设备验证使用明确选择的专用设备或模拟器，不清空用户正式应用数据，不擅自卸载正式版。编译、自动测试、实际供应商调用和真机验收分别报告，不互相替代。只报告本次实际运行的结果；失败或环境阻塞保留真实状态。

## 版本、签名与交付

- 默认发布正式版（Release）安装包，默认不发布 Debug 安装包；只有用户明确要求时才发布 Debug 安装包。Debug 构建可用于内部开发验证，不作为默认交付物。
- 每批新的源码改动，按 `AGENTS.md` 在 `Versions.kt` 中统一递增 `baseVersionName` 和 `baseVersionCode`，一次任务升版一次。默认补丁号递增，已获默认授权；用户指定版本名时遵从，但安装版本码仍须递增。
- 仅文档修改或无源码变更的重复打包不升版。先核对工作树中是否已有本任务的版本变更，不重复递增，也不回退已有版本。
- 正式 APK 沿用最近实际交付正式版的签名，不生成或替换密钥。签名身份入口见 `AGENTS.md`，发布前与实际交付 APK 核对。
- 密钥、Token、密码、录音和用户输入不得进入源码、提交或公开日志；不回显凭据，不把明文密码放到命令行。签名材料保留在源码目录之外。
- Debug 包名为 `org.fcitx.fcitx5.android.debug`，正式包名为 `org.fcitx.fcitx5.android`；不能把 Debug 安装当作正式版覆盖升级验证。
- 仅在明确要求交付或归档时写入 `../deliveries`，核验完成前不覆盖现有交付物。产物核验和必要交付文件按 `docs/development.md` 执行。

## 收尾与沟通

- 检查最终差异和未跟踪文件，确认只改动任务范围，不混入缓存、凭据、测试录音或无关文件。
- 使用简体中文，先说结果。简要说明修改位置、实际验证结果和影响使用的阻塞项；未经验证不称成功。
- 成品只保留功能和使用必需内容，不加入制作说明、自我评价或无关提示；验证缺口在对话中说明。
