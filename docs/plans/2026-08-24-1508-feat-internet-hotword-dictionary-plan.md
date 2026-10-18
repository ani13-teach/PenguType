---
title: Internet Hotword Dictionary - Plan
type: feat
date: 2026-08-24
artifact_contract: ce-unified-plan/v1
artifact_readiness: implementation-ready
product_contract_source: ce-plan-bootstrap
execution: code
---

# Internet Hotword Dictionary - Plan

> 文档性质：2026-08-24 的设计计划，保留当时范围与验收目标，不是当前完成清单。后续拼音个性化已涉及 native 排序，不能把本计划“不修改候选算法”的范围当成整个 fork 的现状。当前说明见 [架构地图](../architecture.md) 和 [开发指南](../development.md)；计划提及的验证脚本/设备必须确认实际存在，不能据此填写通过结果。

## Goal Capsule

- **Objective:** 小企鹅输入法离线提供已确认的网络流行词候选，并在应用升级后保留用户对自定义短语的增删改。
- **Means:** 扩展现有拼音 `customphrase` 模板合并机制，增加独立的网络热词模板和版本标记（KTD1、KTD2）。
- **Authority:** 本计划中的已确认词表和兼容性要求优先于实现便利；现有用户自定义短语优先于内置默认值。
- **Execution profile:** Kotlin、assets 和测试为主；若不修改 native/JNI，可使用项目快速构建路径。
- **Stop conditions:** 若现有未提交改动与本计划目标冲突，或模板合并会覆盖用户数据，应停止实施并先隔离冲突。
- **Tail ownership:** 实现方负责构建、APK 结构与签名验证；真机候选排序仍需设备验收。

## Product Contract

### Summary

为拼音输入增加一份随 APK 发布的网络热词默认词库。词库离线工作，首次安装和后续词表升级时合并到用户 `customphrase`，不引入联网抓取、后台更新或额外权限。

### Problem Frame

当前项目已有光模块行业默认词库及非破坏式合并逻辑，但缺少面向日常网络表达的默认候选。用户已经确认首版词表，希望这些表达能通过完整拼音或约定缩写快速进入候选，同时不破坏已有个人词库。

### Key Decisions

- **“有一说一”使用 `yysy` 缩写。** (session-settled: user-directed — chosen over `u1s1`: 保持输入码为纯字母，避免扩大到 native 数字输入处理) Governs R2.

### Requirements

**候选内容**

- R1. 首版必须覆盖附录中的已确认网络热词，保持用户确认的文字和大小写。
- R2. 普通中文词条和约定缩写均使用仅含英文字母的输入码；约定缩写必须支持 `yyds`、`xswl`、`awsl`、`yysy`、`nsdd`、`zqsg`、`dbq`、`dd`、`pyq`、`plmm`、`plgg`。
- R3. 短缩写和强意图热词应排在靠前候选；容易干扰普通输入的泛化短词不得无条件占据第一候选。

**安装与升级兼容**

- R4. 首次安装时，网络热词必须合并到拼音 `customphrase`，且不得删除同包中的光模块行业默认词。
- R5. 升级词表时只追加新默认项，不覆盖用户已有同键候选，不恢复用户主动删除的旧默认项，也不移除已下架的旧词。
- R6. 同一候选允许拥有完整拼音和缩写两个不同输入码；完全相同的输入码与候选组合不得重复写入。
- R7. 模板缺失、格式错误或合并失败时不得破坏现有 `customphrase`；错误应记录到日志，应用仍可继续启动。

**运行与交付**

- R8. 首版必须完全离线，不增加网络权限、远程词表接口、后台任务或设置开关。
- R9. APK 中必须包含网络热词模板；交付前必须验证 ARM64 ABI、签名和 SHA256。

### Acceptance Examples

- AE1. **Covers R1, R2.** 给定新安装，输入 `pofangle` 时出现“破防了”，输入 `yyds` 时出现“永远的神”。
- AE2. **Covers R4, R5.** 给定用户已有自定义短语和光模块词条，升级到含网络热词的版本后，原条目保持且新热词追加。
- AE3. **Covers R5.** 给定用户删除了旧版内置热词，模板仅新增其他词条后再次升级，已删除旧词不被恢复，新词正常加入。
- AE4. **Covers R6.** “永远的神”可分别通过完整拼音和 `yyds` 找到，但任一输入码下不产生重复内置项。
- AE5. **Covers R7.** 给定损坏模板，启动同步记录错误且原 `customphrase` 字节内容保持不变。

### Scope Boundaries

- 不做在线热词抓取、云端词库、自动定时更新或服务端审核。
- 不新增词库管理设置页；用户仍通过现有“管理自定义短语”界面查看和编辑合并结果。
- 不修改 Fcitx 拼音核心候选算法，不训练或替换 libime 主词典。
- 不清理当前工作树中的 ASR、候选栏、QuickPhrase 或 native 相关未提交改动。

#### Deferred to Follow-Up Work

- 可下载的签名词表、更新频率、内容审核和回滚机制。
- 设置中的网络热词开关、分类启停和一键恢复默认。
- 基于真实输入统计的候选权重自动调优。

## Planning Contract

### Key Technical Decisions

- KTD1. **使用独立 assets 模板并合并到 `customphrase`。** 该路径复用项目现有候选机制，离线可用且无需修改拼音 native 核心。
- KTD2. **将现有光模块专用合并逻辑抽成多模板默认短语合并器。** 每份模板使用独立哈希标记，按“输入码 + 候选值”判重，以支持完整拼音和缩写别名。
- KTD3. **升级采用只追加策略。** 标记文件保存上次模板条目，使用户删除的旧默认项不会因后续模板升级被恢复；模板删除项不反向删除用户文件。
- KTD4. **候选顺序在模板中分级。** 缩写和强意图长词优先，可能与普通输入竞争的短词降低顺序；最终位置以真机 Fcitx 候选结果验收。
- KTD5. **先做纯逻辑测试，再做打包与真机冒烟。** 当前合并代码位于未提交工作树中，字符解析、判重和升级语义应先形成回归测试再重构。

### Implementation Constraints

- 相关的 `DataManager.kt`、CMake 和 assets 已存在未提交改动，实施前必须记录相关 diff 并创建可恢复备份，不得覆盖用户现有工作。
- 输入码只允许 ASCII 字母；混合英文词使用可输入的字母码，例如 `deepseek`、`citybucity`。
- 模板和标记写入必须使用 UTF-8；目标 `customphrase` 更新继续使用原子替换。
- 只有 Kotlin、assets 和测试变化时使用预编译 native 快速构建；若实施中触及 JNI/CMake/native 库则转完整 native 构建。

### Sequencing

U1 定义并校验词表，U2 在此基础上接入通用合并机制，U3 完成打包和候选行为验证。

## Implementation Units

### U1. Create the approved hotword template

- **Goal:** 把已确认词表转换成合法、可审查的 Fcitx 拼音自定义短语模板。
- **Requirements:** R1、R2、R3、R6。
- **Dependencies:** 无。
- **Files:**
  - Create `app/src/main/assets/usr/share/fcitx5/pinyin/internet-hotwords-customphrase`
  - Create `app/src/test/java/org/fcitx/fcitx5/android/data/pinyin/InternetHotwordTemplateTest.kt`
- **Approach:**
  1. 为附录词条生成完整拼音输入码，并为约定缩写增加独立别名。
  2. 使用 `key,order=value` 格式；注释记录分类和维护规则。
  3. 测试直接校验正式模板的 UTF-8、语法、输入码字符集、完全重复项和必备词覆盖。
- **Patterns to follow:** `app/src/main/assets/usr/share/fcitx5/pinyin/optical-module-customphrase` 的文件格式和分类注释。
- **Test scenarios:**
  - 正式模板每个有效行都能解析为非空输入码、合法顺序和非空候选。
  - 所有输入码仅含 `A-Z` 或 `a-z`，且不存在完全相同的“输入码 + 候选值”组合。
  - 附录词条全部出现，约定缩写映射到正确候选。
  - “永远的神”等别名候选可以有不同输入码，不被误判为重复。
- **Verification:** 模板测试通过，人工抽查分类、文字、英文大小写和候选顺序。

### U2. Generalize non-destructive default merging

- **Goal:** 在保留光模块词库和用户数据的前提下，将网络热词模板纳入首次安装与版本升级。
- **Requirements:** R4、R5、R6、R7、R8。
- **Dependencies:** U1。
- **Files:**
  - Modify `app/src/main/java/org/fcitx/fcitx5/android/core/data/DataManager.kt`
  - Create `app/src/main/java/org/fcitx/fcitx5/android/core/data/CustomPhraseDefaultsMerger.kt`
  - Create `app/src/test/java/org/fcitx/fcitx5/android/core/data/CustomPhraseDefaultsMergerTest.kt`
- **Approach:**
  1. 将模板解析、条目标识、追加决策和标记内容生成提取为不依赖 Android 文件 API 的纯逻辑组件。
  2. `DataManager` 顺序处理光模块模板和网络热词模板，每份模板维护独立哈希标记。
  3. 判重身份使用输入码与候选值；模板来源只用于升级标记，不写入候选身份。
  4. 所有实际文件替换仍通过 `AtomicFile`；任一模板失败仅记录该模板错误，不影响其他模板和应用启动。
- **Execution note:** 先为现有光模块合并语义添加特征测试，再重构并接入第二份模板。
- **Patterns to follow:** `DataManager.mergeOpticalModuleCustomPhraseDefaults()`、`replaceAtomically()` 以及现有模板哈希标记语义。
- **Test scenarios:**
  - 空用户文件首次合并时同时得到光模块词和网络热词。
  - 已有用户短语与新模板合并后顺序和内容保持，只有缺失的新默认项追加。
  - 同键同值跳过；同值不同键保留，以支持缩写别名。
  - 用户删除旧默认项后，模板新增其他条目不会恢复已删除项。
  - 模板移除旧词时用户文件不被反向删除。
  - 空行、注释和格式错误行不进入有效条目；不可恢复的模板错误不改写目标内容。
  - 两份模板中一份失败时，另一份仍按自身标记独立处理。
- **Verification:** 单元测试证明首次合并、升级、用户删除、别名、失败隔离和幂等行为；相关 Kotlin 编译通过。

### U3. Package and validate candidate behavior

- **Goal:** 证明模板进入 APK、同步到运行目录，并在拼音候选中按预期可用。
- **Requirements:** R3、R4、R5、R7、R9。
- **Dependencies:** U1、U2。
- **Files:**
  - Modify `app/src/androidTest/java/org/fcitx/fcitx5/android/FcitxTest.kt` or create a focused packaged-asset instrumentation test beside it
  - Update delivery notes only if the project’s existing release documentation requires it
- **Approach:**
  1. 增加打包资源存在性检查，并验证安装同步后的模板与合并结果。
  2. 使用 Kotlin/assets 快速构建路径生成 ARM64 Debug APK；若 diff 出现 native 变化则切换完整构建。
  3. 真机抽查完整拼音、缩写、普通短词和长句，确认无明显重复候选或普通输入劫持。
- **Execution note:** 此单元以安装与运行时冒烟为主要证据，单元测试不能替代真实 Fcitx 候选排序验证。
- **Test scenarios:**
  - APK 包含 `usr/share/fcitx5/pinyin/internet-hotwords-customphrase`。
  - 新安装后 `pofangle`、`qingxujiazhi`、`yyds` 和 `citybucity` 返回对应候选。
  - 升级安装保留一个用户自建短语和一个用户已删除的旧默认词状态。
  - 模板短词不会在无关普通拼音输入下持续占据第一候选。
  - 模拟模板不可读或格式异常时应用可启动，原用户短语仍可使用。
- **Verification:** ARM64 Debug APK 构建成功，包名、ABI、v1/v2 签名和 SHA256 验证通过；有设备时完成候选回归，无设备时明确标记真机排序未验证。

## Verification Contract

- **Static validation:** 词表语法、UTF-8、ASCII 输入码、重复项和必备项测试全部通过。
- **Unit validation:** `CustomPhraseDefaultsMergerTest` 覆盖首次合并、升级幂等、用户删除保留、别名判重和失败隔离。
- **Compile gate:** 相关 Kotlin 单元测试和 `:app:compileDebugKotlin` 通过。
- **Packaging gate:** 快速构建产出的 APK 包含网络热词 asset，且未意外引入新的 ABI 或网络权限。
- **Delivery gate:** `verify-delivery.sh` 检查包名、ARM64 ABI、签名和 SHA256；覆盖交付 APK 前所有检查必须通过。
- **Runtime gate:** 真机输入至少覆盖完整拼音、缩写、混合英文词、普通短词、长句以及升级保留场景。

## Definition of Done

- U1、U2、U3 的验证结果全部通过，且没有失败测试。
- 附录已确认词表可通过合法输入码进入候选，缩写映射正确。
- 首次安装和升级均不覆盖用户短语，用户删除的旧默认项不会被恢复。
- 光模块行业默认词库继续存在并通过原有行为回归。
- APK 不新增联网权限、后台任务或远程配置。
- 交付 APK 的包名、ARM64 ABI、签名和 SHA256 验证通过。
- 未使用的实验代码、临时词表和调试日志已清理；用户原有未提交改动未被纳入或回退。
- 无设备时，交付说明明确列出未完成的真机候选排序验证。

## Appendix

### Approved First-Release Catalog

**近期网络热词：** DeepSeek、深度求索、敬自己一杯、助我破鼎、基础不基础、情绪价值、如何呢又能怎、村咖、来财、浪浪山小妖怪、爱你老己、活人感、赛博对账、情绪消费、初代同事、窝囊旅游、反向旅游、具身智能、多巴胺排毒、谷子经济、预制人生、韧性、苏超。

**近年高频流行词：** 班味儿、去班味儿、松弛感、主理人、浓人、淡人、硬控、水灵灵地、小孩哥、小孩姐、显眼包、电子榨菜、脆皮年轻人、多巴胺穿搭、新中式、搭子、饭搭子、旅游搭子、学习搭子、情绪稳定、精神状态、含金量还在上升、City不City、黑神话悟空、偏偏你最争气。

**通用网络表达：** 破防了、上头、下头、拿捏、整活、绝绝子、离大谱、太离谱了、退退退、我真的会谢、大无语事件、尊嘟假嘟、泰裤辣、栓Q、芭比Q了、你个老六、神仙操作、梦幻联动、高能预警、名场面、名场面预定、爷青回、DNA动了、狠狠共情、代入感太强、笑不活了、笑发财了。

**职场与生活热词：** 打工人、干饭人、卷王、内卷、反内卷、躺平、摆烂、摸鱼、搬砖、社恐、社牛、佛系、精神内耗、情绪内耗、职场搭子、同事搭子、牛马、牛马生活、班味十足、发疯文学、没苦硬吃、泼天富贵、接住泼天富贵、颗粒度对齐、向上管理、情绪价值拉满。

**社交平台常用词：** 吃瓜、围观、前排、蹲后续、蹲一个、求链接、求同款、码住、种草、拔草、避雷、安利、打卡、晒图、返图、扩列、互关、回关、私信、已读不回、秒回、收藏吃灰、一键三连、点赞收藏、关注走一波、评论区见、互联网嘴替。

**游戏与二次元用语：** 开黑、组队、上分、带飞、躺赢、翻车、开挂、欧皇、非酋、氪金、肝帝、萌新、大佬、大神、高玩、满血复活、残血反杀、极限操作、团灭、破圈、出圈、谷子、吃谷、晒谷、痛包、痛车、厨力、梦女、推し、二创、同人、官配、意难平。

**缩写映射：** `yyds`→永远的神，`xswl`→笑死我了，`awsl`→啊我死了，`yysy`→有一说一，`nsdd`→你说得对，`zqsg`→真情实感，`dbq`→对不起，`dd`→滴滴，`pyq`→朋友圈，`plmm`→漂亮妹妹，`plgg`→漂亮哥哥。

**低频长句：** 千百次练习只为这一刻、从从容容游刃有余、匆匆忙忙连滚带爬、生活给我一巴掌、年轻人有自己的生活方式、不是不报时候未到、这泼天的富贵终于轮到我了、理想很丰满现实很骨感。

### Research Breadcrumbs

- `app/src/main/java/org/fcitx/fcitx5/android/core/data/DataManager.kt`：现有光模块默认短语合并、模板哈希标记和原子替换。
- `app/src/main/assets/usr/share/fcitx5/pinyin/optical-module-customphrase`：当前模板格式和排序示例。
- `app/src/main/java/org/fcitx/fcitx5/android/ui/main/settings/PinyinCustomPhraseFragment.kt`：输入码仅允许英文字母，以及用户编辑入口。
- `lib/fcitx5-chinese-addons/src/main/cpp/fcitx5-chinese-addons/im/pinyin/pinyin.cpp`：运行时读取 `pinyin/customphrase` 的现有路径。
