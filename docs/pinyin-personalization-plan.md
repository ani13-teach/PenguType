# 快速个性化学习实现契约

> 文档性质：实施时的设计/分工记录，包含当时工具路径、设备状态和任务范围，不是当前功能验收报告。当前行为与维护入口见 [架构地图](architecture.md) 和 [开发指南](development.md)；不能据此认定计划中所有测试已通过。

目标：nh 等简拼下保留多个偏好，主动纠正迅速但有限提权；重复纠正形成长期偏好；本地上下文辅助，无可靠上下文稳定回退。兼顾局部纠正、逐词新词、密码隐私、持久化、手动置顶/预置模板优先级。

本次不改旧 user.history 格式、不清空数据、不增加云服务、不从 Backspace 猜测删除历史、不安装/发布正式版。既有未跟踪 `_nul` 和 `core/kenlm/` 不动。

## 文件所有权

- A (preferences)：addon im/pinyin/personalization.h/.cpp、同目录 CMakeLists.txt、新 test/personalization/ 全部文件。
- B (libime)：libime src/libime/pinyin/pinyinlearning.h、pinyincontext.h/.cpp、该目录 CMakeLists.txt、test/testpinyincontext.cpp。
- C (integration)：addon im/pinyin/pinyin.h/.cpp、pinyincandidate.h/.cpp、test/testpinyin.cpp。
- D (Android)：app core/FcitxAPI.kt、Fcitx.kt、CapabilityFlag.kt；input/FcitxInputMethodService.kt、新 PersonalizationContextSnapshot.kt；app native-lib.cpp、androidfrontend.h/.cpp/_public.h；新增相关 JVM/instrumentation 测试。

所有路径相对 project 内各自既有源码位置。不得修改他人文件；跨边界问题报告父代理。不得同时跑 Gradle/CMake 构建，共同构建留给集成与 tester。各 worker 可运行独立纯逻辑测试。

## B 向 C 提供的固定 API

新增 `libime/pinyin/pinyinlearning.h`，C++ owning 值类型：

```cpp
namespace libime {
enum class PinyinInputKind { Full, Abbreviated, Mixed, Correction };
enum class PinyinSelectionIntent { Passive, ExplicitDefault, ExplicitAlternative };
struct PinyinCandidateFeature {
    std::string input; // 本候选实际消费的原始拼写，规范化小写但保留边界
    std::string text;
    std::string encodedPinyin;
    PinyinInputKind kind = PinyinInputKind::Full;
    size_t from = 0, to = 0; // 原始输入绝对范围
    float baseScore = 0;
    size_t originalOrder = 0;
};
struct PinyinLearningSpan {
    PinyinCandidateFeature chosen;
    PinyinSelectionIntent intent = PinyinSelectionIntent::Passive;
};
struct PinyinLearnOptions {
    bool learnNewWord = true;
    bool updateHistory = true;
};
using PinyinCandidateScoreProvider = std::function<float(const PinyinCandidateFeature &)>;
}
```

PinyinContext 新增：

```cpp
void setCandidateScoreProvider(PinyinCandidateScoreProvider provider);
PinyinCandidateFeature candidateFeatureToCursor(size_t idx) const;
void selectCandidatesToCursor(size_t idx, PinyinSelectionIntent intent,
                              const PinyinCandidateFeature &shownDefault);
void selectCustom(size_t inputLength, std::string_view segment,
                  std::string_view encodedPinyin, PinyinSelectionIntent intent,
                  const PinyinCandidateFeature &shownDefault);
std::vector<PinyinLearningSpan> learningSpans() const;
void learn(const PinyinLearnOptions &options);
```

保留全部旧 overload。选择证据跟 selected_ 生命周期一致；取消/退格不保留已撤销证据。整句备选与显示默认对齐，只将不同且可靠对齐片段记 ExplicitAlternative；相同部分弱信号；无法对齐保守降级。候选排序同步且稳定，完整/部分消费不混乱，在截断前及 candidatesToCursor 都应用；provider 加分有限且非有限值忽略，无 provider 保持旧行为。不因重排破坏 n-best 身份、原始 idx 或读音。明确多段手动组词可放宽原四音节限制至最多 16 音节，普通默认整句保持旧限制。不要扩大 decoder 自动造词。

## A 向 C 提供的固定 API

namespace `fcitx::personalization`，只用标准 C++17 库。

```cpp
enum class InputKind { Full, Abbreviated, Mixed, Correction };
enum class Intent { Passive, Default, Alternative };
struct Query {
    std::string input;
    std::string text;
    std::string encodedPinyin;
    std::string scheme; // 空为全拼，双拼为稳定方案身份
    InputKind kind = InputKind::Full;
    std::string contextKey; // 稳定哈希后的有界上下文特征，空表示无可靠上下文
};
struct Observation { Query query; Intent intent = Intent::Passive; };
using LearningId = uint64_t;
class PreferenceStore {
public:
    float score(const Query &) const;
    LearningId observe(const std::vector<Observation> &); // 一次非敏感提交是一个使用事件
    bool undo(LearningId); // 有界近期撤销，精确恢复该批次增量，可用于测试/以后接入；本次不凭退格自动调用
    void forget(const Query &);
    void setManualPin(const std::string &input, const std::string &text, bool pinned);
    bool isManualPinned(const std::string &input, const std::string &text) const;
    bool load(std::istream &); // 临时对象加载，坏数据不损现有状态
    bool save(std::ostream &) const;
    bool dirty() const;
    void markSaved();
};
```

允许增加私有实现，不改上述方法签名。score 必须有限有上限；强输入码偏好保留精确输入记录，但同 text/非空完整读音/scheme 的 Full、Abbreviated、Mixed 可共享至多 8 分主动选词奖励，取最大证据而不按输入形式累加；Correction、无读音词条保持精确隔离，不同方案/读音不共享强奖励。派生索引不序列化，旧 v1 文件直接重建；撤销、遗忘和加载同步更新索引，普通形式遗忘清除同词/读音/方案的全部普通输入来源及其上下文，防止恢复提权。有限共享词汇常用度；Default/Passive 不晋升强偏好，默认接受加分需饱和；短期按 observe 使用事件衰退，长期强记录不按使用衰退；contextKey 低支持度贡献受限。可设置容量：优先清弱记录；容量全强时不删除已确认强记录，可拒绝新增记录，但仍允许更新已有记录。序列化有版本、字段/数量/长度校验和严格数值校验，不保存裸周围文本。独立单元测试覆盖多偏好、迅速提升、重复长记、衰退、误选恢复、反馈循环、类别与双拼隔离、撤销、坏文件。

## C 集成职责

适配 A/B feature，传正确双拼方案身份。在列表最终合并后保存当时实际显示默认 feature，以此区分选择信号，不用 libime idx==0 判断。普通选择/pin/forget/customphrase 保持候选 idx 正确。仅实际完成的非敏感拼音提交 observe 一次，learn({true,false}) 避免旧 history 再重复强化，旧 history 仍加载。不把全部整句默认视为强信号。

在新的组合/输入更新边界使用冻结的可靠上下文与偏好状态；异步周围文本事件只缓存，不触发 updateUI。输入字段改变/无效 surrounding 清理上下文；敏感字段不评分、不观察、不保存输入上下文、不 initPredict 接续敏感文本。组合中的 selectedSentence 可以作为局部上下文，但必须满足非敏感范围。

优先级：手动固定位置/明确 pin > 自动个性化 > 预置热词有限基础分 > 基础排序。加载两个模板，以 input/text/order 三元组识别未改默认项，模板默认不能硬抢位；非模板用户自定义短语保留既有固定顺序。旧模板与完全相同的旧手动 pin 不可分辨：默认视为模板，新的明确 pin 写 sidecar 元数据，需在最终交付说明此兼容限制。不要迁移或改写模板文件。

新增 pinyin/user.preferences sidecar，safeSave 原子替换，合并调度保存并纳入 save()，失败保留 dirty。使用 fcitx 数据路径加载两个既有模板（先确认资产包路径），不要扫描用户目录。保留 user.dict/history 的既有保存行为。候选删除/forget 清理相关偏好，后续改选可恢复此前误选。偏好不能创造 decoder 已剪掉的候选。

## D 上下文桥契约

新增 Kotlin FcitxAPI/Fcitx/native JNI 的 `updatePersonalizationContext(editorEpoch: Long, revision: Long, leftText: String, reliable: Boolean)`，frontend public addon function 同名，签名 native int64_t,int64_t,string,bool。通过已有 frontend inputContext.surroundingText() setText 或 invalidate 并 updateSurroundingText() 提供 C 标准 surrounding 事件。epoch/revision 在 frontend 丢弃旧请求，epoch 变化先 invalidate。字段结束也 invalidate，队列顺序和 flag/focus 更新保持安全。

只读取有限左侧文本（最多128 Unicode codepoint），排除 composing 段；选择区间、不可靠坐标/读取失败、旧字段、ASR draft隔离、Password/Sensitive 都 invalidate，不能记录文本日志。新字段确保第一次取文本前 native上下文失效；保持输入法预编辑/语音现有行为。UTF-16/codepoint 明确换算。补 TYPE_CLASS_NUMBER + TYPE_NUMBER_VARIATION_PASSWORD 为 Password；IME_FLAG_NO_PERSONALIZED_LEARNING 等继续使用既有 flag。增加纯快照逻辑和隐私flag测试。真实设备测试仅用 debug 包和专用测试编辑器，不碰正式数据。

## 验证顺序

worker交付后父代理检查实际 diff；reviewer只读进行循环风险审查，修复对应归属文件直到无高风险；再 tester统一运行针对性逻辑测试、JVM、native arm64 debug构建和模拟器instrumentation。本机 emulator-5554 已连接（初始 adb devices），不擅自重启/清空模拟器。JDK21 C:/DevTools/jdk-21，SDK C:/Android/Sdk，ECM C:/Users/jch/fcitx/tools/ecm/share/ECM/cmake，gettext C:/Users/jch/fcitx/tools/gettext/bin。测试命令真实退出码必需；未执行或受阻必须说明，不用构建成功代替行为验证。
