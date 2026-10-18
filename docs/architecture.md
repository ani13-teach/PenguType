# 架构与维护地图

[返回项目说明](../README.md) · [使用与隐私](usage-and-privacy.md) · [开发与发布](development.md)

范围：`project` 目录中的输入法源码。

## 1. 工作区与仓库结构

```text
C:/Users/jch/fcitx/
├─ project/          唯一日常开发源码与 Git 仓库
├─ deliveries/       已核验交付物及其说明/哈希
├─ history/          历史源码与构建归档，只读参照
│  └─ release-build-历史构建副本/  旧打包源码，不作为实现源
├─ evidence/         截图、日志、UI 检查证据
├─ tools/            本机 ECM、Gettext 与维护脚本
├─ environment/      本机环境脚本（使用前检查路径）
└─ release-signing/  独立签名材料，不进入源码或公开日志

project/
├─ app/              Android 应用、Kotlin UI/IME、JNI、资源、测试
├─ lib/              Fcitx5、libime、中文插件及其他原生依赖
├─ plugin/           可选输入法插件模块
├─ build-logic/      Gradle 约定插件、版本、native/签名逻辑
├─ codegen/          代码生成相关模块
├─ gradle/           Wrapper 与依赖配置
├─ docs/             当前使用/开发说明与历史设计记录
├─ .agent-backups/   历史修改备份，不当作当前实现
├─ README.md         项目入口
└─ AGENTS.md         维护约定
```

日常修改和构建只在 `project`。不在其他副本“顺手修一份”，不清理用户已有未跟踪文件。不把 `build/`、`.cxx/`、`.gradle/` 或生成资产当源码真值。

以下 `app` 路径中的 Kotlin 包根为：
`app/src/main/java/org/fcitx/fcitx5/android/`。

## 2. 输入法核心

主要边界：

- `input/FcitxInputMethodService.kt`：编辑器生命周期、输入提交、语音草稿及拼音上下文桥。
- `input/InputView.kt`：输入 UI 与语音期间触摸拦截。
- `core/Fcitx.kt`、`core/FcitxAPI.kt`：Android 到 Fcitx 原生核心的接口。
- `app/src/main/cpp/native-lib.cpp`：JNI 接线。
- 原生 `androidfrontend`：Android 编辑器与 Fcitx 输入上下文的桥接。
- `input/keyboard/`、`input/bar/`、`input/picker/`：键盘、候选/工具栏、符号面板。

保留已有服务、会话代次与核心线程边界；小改动不要引入第二套输入提交数据流。编辑器切换和异步结果必须校验归属，不能直接提交到“当前任意输入框”。

## 3. 语音识别数据流

```text
空格长按 / 工具栏按钮
  → FcitxInputMethodService（编辑器归属）
  → AsrSessionController（连接/录音/识别/收尾/取消）
  → AudioRecorder（麦克风 PCM16）
      ├─ HTTP：临时 WAV → AsrClient → 整段结果 → 原编辑器 + 历史
      └─ 实时：PCM 分帧 → TencentRealtimeAsrClient
               → 临时草稿 / 稳定句 → 原编辑器 + 历史
```

| 文件（包根下） | 责任 |
|---|---|
| `asr/AsrSettings.kt` | 供应商、固定模型/端点、凭据加密、HTTP 超时重试配置 |
| `asr/AudioRecorder.kt` | 16 kHz、单声道 PCM16；最长 60 秒；尽力使用 AEC/NS |
| `asr/AsrSessionController.kt` | 会话状态、停止/取消、连接及收尾时限、临时录音清理 |
| `asr/AsrClient.kt` | MiMo/混元 HTTP 请求与错误/重试策略 |
| `asr/TencentRealtimeProtocol.kt` | WebSocket 参数、HMAC-SHA1 签名、结果协议 |
| `asr/TencentRealtimeAsrClient.kt` | 流式连接、分帧、结束与事件处理 |
| `asr/AsrHistoryRepository.kt` | 文字历史持久化，最多 2000 条 |
| `ui/main/settings/asr/` | 供应商配置、权限、重试设置、历史页面 |

### 协议与状态约束

- MiMo：`https://api.xiaomimimo.com/v1/chat/completions`，`api-key`；聊天消息包含 WAV Base64 data URI。
- 混元：`https://tokenhub.tencentmaas.com/v1/wand/asrproxy/sync_transcribe`，Bearer；JSON 携带音频数据与 `voice_encode_format=wav`。
- 腾讯实时：`wss://asr.cloud.tencent.com/asr/v2/{AppId}`；按参数签名，服务就绪后才开始录音，6400 字节/约 200ms PCM 帧；结束发送 `{"type":"end"}`，等待服务最终结果。
- HTTP 重试固定该次请求的供应商与凭据，受总时限约束；实时没有自动重连/切模型，不套 HTTP 重试策略。
- 实时草稿与稳定句分别处理，稳定句去重；取消不回滚已提交句子。
- 麦克风不等于系统音频采集。回声/降噪效果取决于设备；不改变播放音量、通信模式或系统输入路由。

增加供应商时需同时检查设置、凭据类型、协议、错误脱敏、取消与编辑器归属、测试、隐私文档。不要只增加一个 URL 就宣称兼容。

## 4. 默认短语与热词

资产：

- `app/src/main/assets/usr/share/fcitx5/pinyin/optical-module-customphrase`
- `app/src/main/assets/usr/share/fcitx5/pinyin/internet-hotwords-customphrase`

`core/data/DataManager.kt` 负责数据同步与实际写入；`CustomPhraseDefaultsMerger.kt` 负责模板解析、判重和追加决策。每个模板独立哈希/历史条目标记，以“输入码＋候选文字”判重，通过原子替换写入 `pinyin/customphrase`。

维护约束：保留用户增删改，只追加新增默认项；旧默认项被用户删除后不随升级恢复，模板下架也不反向删除用户内容。目标文件不存在时重建；模板损坏独立失败，不影响其他模板。不要把此机制误写成在线词库或 ASR 供应商热词。

## 5. 拼音个性化与上下文桥

原生主目录：
`lib/fcitx5-chinese-addons/src/main/cpp/fcitx5-chinese-addons/im/pinyin/`。

- `personalization.h/.cpp`：有界的 `PreferenceStore`、评分、观察、撤销接口、序列化校验。
- `pinyin.cpp` 与候选相关文件：在最终候选列表中应用偏好，区分实际显示默认与显式改选，完成非敏感提交后学习。
- `lib/libime/src/main/cpp/libime/src/libime/pinyin/`：候选特征、选择证据、分段学习接口。
- Android `input/PersonalizationContextSnapshot.kt` 与 `FcitxInputMethodService.kt`：读取有限、可靠左侧文本，通过现有 JNI/frontend 接口更新上下文。

设计边界：

1. 手动固定/明确 pin 优先；自动个性化加分有限，默认模板为软候选，不无条件抢占第一。
2. 依据输入边界、全拼/双拼方案、类别及读音隔离强偏好；默认接受只产生受限弱信号。
3. 左侧文本最多 128 码点；密码/敏感字段、旧字段、不可靠坐标、选择区间及语音草稿隔离等情况下上下文失效。
4. 周围文本更新不能任意触发候选 UI 重排；新输入/组合边界使用可靠快照，旧异步请求由代次/修订信息过滤。
5. `pinyin/user.preferences` 是独立偏好 sidecar，原子保存；不清空或改写旧 `user.history` 格式，不把裸周围文本落盘。
6. 不从 Backspace 推断自动撤销；不能凭偏好创造被解码器剪掉的候选。

旧默认模板与完全相同的旧手动固定项存在识别歧义，不宣称已自动迁移所有历史固定意图。更多设计细节见 [原始计划](pinyin-personalization-plan.md)，但实施状态须查源码及实际测试。

## 6. 符号常用区

`input/picker/SymbolUsageModel.kt`：真实使用统计、时间衰减、隐藏/恢复及排序。
`SymbolUsageHistory.kt`：私有 SharedPreferences 持久化与旧记录迁移。
`SymbolPickerAdapter.kt` / `SymbolPickerLayout.kt`：常用分类、长按菜单、侧栏和符号网格。
`data/prefs/AppPrefs.kt`：半衰期设置，默认 30 天，范围 1–180 天。

不通过预置集合或旧 pin 身份虚构点击；衰减只影响排序，不删除历史。

## 7. 测试地图

| 范围 | 已有测试入口 |
|---|---|
| HTTP 时限 | `app/src/test/.../asr/AsrTimeoutContractTest.kt` |
| 实时协议、签名、分帧、文字 | `TencentRealtimeProtocolTest`、`TencentRealtimeSignatureTest`、`PcmFrameAssemblerTest`、`RealtimeTranscriptTest` |
| 语音编辑器草稿 | `input/SpeechDraftSessionTest.kt` |
| 热词资产和合并 | `InternetHotwordTemplateTest`、`CustomPhraseDefaultsMergerTest` |
| 拼音上下文和隐私 flag | `PersonalizationContextSnapshotTest`、`PersonalizationCapabilityFlagsTest` |
| 符号常用与排序 | `SymbolCommonStateTest`、`SymbolUsageOrderTest` |
| 键盘/候选契约 | `LanguageSwitchTest`、`UnifiedExpandedCandidateUiContractTest` |
| 设备集成 | `app/src/androidTest/java/.../input/` 的上下文、IME、按键路由与语言键测试 |
| 原生偏好 | 中文插件 `test/personalization/` 的独立 C++17 测试；另有拼音/libime 集成测试 |

`app/src/test/...` 中省略的前缀为 `java/org/fcitx/fcitx5/android/`。测试存在不代表已运行，契约测试不替代真实供应商调用或 UI 验收。命令见 [开发指南](development.md)。

## 8. 配置真值与待验证项

- 版本/SDK/NDK/CMake：`build-logic/convention/src/main/kotlin/Versions.kt`。
- 环境变量与属性优先级：同目录 `Utils.kt`。
- 版本名、ABI、签名来源：同目录 `ProjectExtensions.kt`。
- Release 签名接线：`AndroidAppConventionPlugin.kt`；预编译开关：`NativeBaseConventionPlugin.kt`、`FcitxComponentPlugin.kt` 及 `app/build.gradle.kts`。
- 语音模型、凭据和默认时限：`asr/AsrSettings.kt`；实时模型：`TencentRealtimeProtocol.kt`。

仍需根据具体任务验证：供应商服务权限和额度、各编辑器预编辑兼容性、取消/换字段竞态、设备回声消除、其他 ABI、升级数据保留、实际 APK 签名和源码对应关系。

已知隐私边界包括明文识别历史、系统备份规则及 HTTP 错误响应日志；不能对外作“完全离线”“所有敏感字段禁用语音”或“数据绝不备份”的承诺。详见 [隐私说明](usage-and-privacy.md)。
