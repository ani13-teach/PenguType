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
      ├─ HTTP：内存 PCM → MP3 / WAV 回退 → AsrClient → 整段结果 → 原编辑器 + 历史
      └─ 实时：PCM 分帧 → TencentRealtimeAsrClient
               → 临时草稿 / 稳定句 → 原编辑器 + 历史
```

| 文件（包根下） | 责任 |
|---|---|
| `asr/AsrSettings.kt` | 供应商、固定模型/端点、凭据加密、HTTP 超时重试配置 |
| `asr/AudioRecorder.kt` | 16 kHz、单声道 PCM16；最长 60 秒；尽力使用 AEC/NS |
| `asr/AsrSessionController.kt` | 会话状态、停止/取消、连接及收尾时限、编辑器归属 |
| `asr/RecordedAudio.kt` | 内存 PCM、上传格式、WAV 封装 |
| `asr/Mp3AudioEncoder.kt` | 16 kHz 单声道、32 kbps MP3 编码；本地失败或体积不减时回退 WAV |
| `asr/AsrHttpProtocol.kt` | 两家 HTTP 请求格式、响应解析；不可变请求体供重试复用 |
| `asr/AsrAttemptTiming.kt` | 单调时钟统计 DNS、连接、TLS、上传、等待与读取；保留未完成阶段 |
| `asr/AsrClient.kt` | 后台编码/请求构建、HTTP 调用、取消与重试策略 |
| `asr/TencentRealtimeProtocol.kt` | WebSocket 参数、HMAC-SHA1 签名、结果协议 |
| `asr/TencentRealtimeAsrClient.kt` | 流式连接、分帧、结束与事件处理 |
| `asr/AsrHistoryRepository.kt` | 文字历史持久化，最多 2000 条 |
| `ui/main/settings/asr/` | 供应商配置、权限、重试设置、历史页面 |

### 协议与状态约束

- MiMo：`https://api.xiaomimimo.com/v1/chat/completions`，`api-key`；聊天消息包含 MP3 的 `audio/mpeg` Base64 data URI；WAV 回退使用 `audio/wav`。
- 混元：`https://tokenhub.tencentmaas.com/v1/wand/asrproxy/sync_transcribe`，Bearer；JSON 携带音频 Base64，`voice_encode_format` 与实际 `mp3` / `wav` 编码一致。
- 腾讯实时：`wss://asr.cloud.tencent.com/asr/v2/{AppId}`；按参数签名，服务就绪后才开始录音，6400 字节/约 200ms PCM 帧；结束发送 `{"type":"end"}`，等待服务最终结果。
- HTTP 音频仅在内存处理，不写临时文件；编码、Base64、JSON 构建与解析均在 IO 调度器。每次识别构建一次可重放请求，重试保持供应商、凭据和请求体不变；总时限包含编码、构建、网络和重试等待。底层连接自动重试关闭，由用户设置的应用层重试控制次数。
- 日志记录停录、编码、请求构建、解析及网络阶段的观测值，不记录音频、凭据或服务端响应正文，不把写出速率当作实测链路带宽。TLS 是连接耗时的子项，不与连接时间重复相加。识别历史耗时从结束录音开始计算，包含停录收尾。
- 实时没有自动重连/切模型，不套 HTTP 重试策略。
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

- `personalization.h/.cpp`：有界的 `PreferenceStore`、主动/默认弱信号、快速响应、拼写频率共享、组合支持、有界淘汰、保护槽位重排、事件撤销和 v3 序列化校验。
- `pinyin.cpp` 与候选相关文件：在最终候选列表中应用偏好，区分实际显示默认与显式改选，完成非敏感提交后学习。
- `lib/libime/src/main/cpp/libime/src/libime/pinyin/`：候选特征、`PinyinSelectionSource` 来源、拥有型真实选择快照 `selectionSnapshots()`，以及校验连续分选和读音的 `completedComposition()`。
- Android `input/PersonalizationContextSnapshot.kt` 与 `FcitxInputMethodService.kt`：读取有限、可靠左侧文本，通过现有 JNI/frontend 接口更新上下文。

设计边界：

1. 手动固定/明确 pin 优先；解码器原始顺序、native candidateIndex 和模板 soft 锚点不加学习分。symbol/Lua 展开后、刷新真实默认项前，在最终可见列表分配保护槽位；高等级先分配，同级按明确选择序号和稳定身份。资源不足时保留高优先项与剩余原相对顺序。
2. 精确身份含规范化输入、文字、读音、方案和类别。主动点选/数字键含首项计强信号，默认接受计弱信号，自动选择不学；主动一次短期前 3，同组连续两次竞争第一，近期按同组 8 次有效选择过期。长期 1/2/3/4 次目标前 8/5/3/1，上限 15。正常拼写同词同读音汇总累计主动次数（上限 15），不复制原始学习记录；近期连续选择按各自精确输入计算，默认接受保持弱信号，不跨纠错或方案共享。容量满时有界替换未固定的弱旧记录。
3. 左侧文本最多 128 码点，回声预测使用同一窗口规则；密码/敏感字段、旧字段、不可靠坐标、选择区间和 HTTP/实时语音隔离时上下文失效。同次完整可靠分选立即形成整词；跨次仅连接两段已证明相邻的真实提交，同一组合第 3 次后产生整词，缺少回声或读音不拼接。派生词使用独立词典槽，由偏好数据重建并随撤销、遗忘、淘汰同步。
4. 周围文本更新不能任意触发候选 UI 重排；新输入/组合边界使用可靠快照，旧异步请求由代次/修订信息过滤。
5. `pinyin/user.preferences` 写 v3、读 v1/v2/v3，保存计数、弱支持、近期、组合和 pins；坏流事务性拒绝并保护原件。v1 不推算次数，v2 保留已有计数；首次覆盖前原子备份对应 `.v1.bak`/`.v2.bak`，失败保持原文件和 dirty。safeSave 成功才标记 clean；不改旧 `user.history` 格式，不把裸周围文本落盘。
6. 不从 Backspace 推断自动撤销。候选动作 ID 3 仅对同 InputContext 最近一次有效提交的精确已学身份开放，重放最多 64 个事件撤销排序/组合支持并同步派生词典，不撤销文本和独立 history。其他提交/forget/隐私切换使入口失效；Android 现有动作桥透传整数 ID。清除全部学习保留手动 pins 和自定义短语；清空前未完成组合不在完成时重新写回旧学习。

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
| 音频压缩、独立解码、WAV 回退和取消 | `AsrAudioEncoderTest` |
| HTTP 格式、请求重放与响应解析 | `AsrHttpProtocolTest` |
| 分阶段计时、连接复用与未完成阶段 | `AsrAttemptTimingTest` |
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

已知隐私边界包括明文识别历史与系统备份规则；不能对外作“完全离线”“所有敏感字段禁用语音”或“数据绝不备份”的承诺。详见 [隐私说明](usage-and-privacy.md)。
