/*
 * SPDX-FileCopyrightText: 2017-2017 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 */

#include "pinyin.h"

// Use relative path so we don't need import export target.
// We want to keep cloudpinyin logic but don't call it.
#include "../../modules/cloudpinyin/cloudpinyin_public.h"
#include "config.h"
#include "candidateorder.h"
#include "customphrase.h"
#include "notifications_public.h"
#include "pinyincandidate.h"
#include "pinyinhelper_public.h"
#include "punctuation_public.h"
#include "spell_public.h"
#include "workerthread.h"
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <limits>
#include <ctime>
#include <exception>
#include <fcitx-config/iniparser.h>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/charutils.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/eventloopinterface.h>
#include <fcitx-utils/fdstreambuf.h>
#include <fcitx-utils/i18n.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/macros.h>
#include <fcitx-utils/misc.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/stringutils.h>
#include <fcitx-utils/textformatflags.h>
#include <fcitx-utils/unixfd.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/action.h>
#include <fcitx/addoninstance.h>
#include <fcitx/candidatelist.h>
#include <fcitx/event.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodentry.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/statusarea.h>
#include <fcitx/surroundingtext.h>
#include <fcitx/text.h>
#include <fcitx/userinterface.h>
#include <fcitx/userinterfacemanager.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <ios>
#include <istream>
#include <iterator>
#include <libime/core/historybigram.h>
#include <libime/core/languagemodel.h>
#include <libime/core/lattice.h>
#include <libime/core/triedictionary.h>
#include <libime/core/userlanguagemodel.h>
#include <libime/pinyin/pinyincontext.h>
#include <libime/pinyin/pinyincorrectionprofile.h>
#include <libime/pinyin/pinyindecoder.h>
#include <libime/pinyin/pinyindictionary.h>
#include <libime/pinyin/pinyinencoder.h>
#include <libime/pinyin/pinyinime.h>
#include <libime/pinyin/pinyinprediction.h>
#include <libime/pinyin/shuangpinprofile.h>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <quickphrase_public.h>
#include <ranges>
#include <regex>
#include <stdexcept>
#include <sstream>
#include <deque>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef FCITX_HAS_LUA
#include <luaaddon_public.h>
#endif

namespace fcitx {

namespace {

FCITX_DEFINE_LOG_CATEGORY(pinyin, "pinyin");

#define PINYIN_DEBUG() FCITX_LOGC(pinyin, Debug)
#define PINYIN_ERROR() FCITX_LOGC(pinyin, Error)

template <typename T>
std::unique_ptr<CandidateList>
predictCandidateList(PinyinEngine *engine, const std::vector<T> &words) {
    if (words.empty()) {
        return nullptr;
    }
    auto candidateList = std::make_unique<CommonCandidateList>();
    for (const auto &word : words) {
        if constexpr (std::is_same_v<T, std::string>) {
            candidateList->append<PinyinPredictCandidateWord>(engine, word);
        } else if constexpr (std::is_same_v<
                                 T,
                                 std::pair<std::string,
                                           libime::PinyinPredictionSource>>) {

            if (word.second == libime::PinyinPredictionSource::Model) {
                candidateList->append<PinyinPredictCandidateWord>(engine,
                                                                  word.first);
            } else if (word.second ==
                       libime::PinyinPredictionSource::Dictionary) {
                candidateList->append<PinyinPredictDictCandidateWord>(
                    engine, word.first);
            }
        }
    }
    candidateList->setSelectionKey(engine->selectionKeys());
    candidateList->setPageSize(*engine->config().pageSize);
    if (!candidateList->empty()) {
        candidateList->setGlobalCursorIndex(0);
    }
    return candidateList;
}

std::tuple<bool, int> englishNess(const std::string &input, bool sp) {
    const auto pys = stringutils::split(input, " ");
    constexpr int fullWeight = -2;
    constexpr int shortWeight = 3;
    constexpr int invalidWeight = 6;
    constexpr int defaultWeight = shortWeight;
    int weight = 0;
    if (std::ranges::any_of(input, charutils::isupper)) {
        return {true,
                std::max<size_t>(1, ((invalidWeight * pys.size()) + 7) / 10)};
    }

    for (const auto &py : pys) {
        if (sp) {
            if (py.size() == 2) {
                weight += fullWeight / 2;
            } else {
                weight += invalidWeight;
            }
        } else {
            if (py == "ng") {
                weight += fullWeight;
            } else {
                auto firstChr = py[0];
                if (firstChr == '\'') {
                    return {false, 0};
                }
                if (firstChr == 'i' || firstChr == 'u' || firstChr == 'v') {
                    weight += invalidWeight;
                } else if (py.size() <= 2) {
                    weight += shortWeight;
                } else if (py.find_first_of("aeiou") != std::string::npos) {
                    weight += fullWeight;
                } else {
                    weight += defaultWeight;
                }
            }
        }
    }

    if (weight < 0) {
        return {false, 0};
    }
    return {false, (weight + 7) / 10};
}

bool isStroke(const std::string &input) {
    static const std::unordered_set<char> py{'h', 'p', 's', 'z', 'n'};
    return std::all_of(input.begin(), input.end(),
                       [](char c) { return py.count(c); });
}

std::string getEncodedPinyin(const libime::SentenceResult &result) {
    std::string encodedPinyin;
    bool validPinyin = std::all_of(
        result.sentence().begin(), result.sentence().end(),
        [](const libime::LatticeNode *node) {
            if (node->word().empty()) {
                return true;
            }
            const auto *pinyinNode =
                static_cast<const libime::PinyinLatticeNode *>(node);
            return !pinyinNode->encodedPinyin().empty() &&
                   pinyinNode->encodedPinyin().size() % 2 == 0;
        });
    if (validPinyin) {
        for (const auto *node : result.sentence()) {
            const auto *pinyinNode =
                static_cast<const libime::PinyinLatticeNode *>(node);
            encodedPinyin.insert(encodedPinyin.end(),
                                 pinyinNode->encodedPinyin().begin(),
                                 pinyinNode->encodedPinyin().end());
        }
    }
    return encodedPinyin;
}

std::optional<int> selectCharFromCandidateIndex(const Key &key,
                                                PinyinEngineConfig &config) {
    if (key.check(*config.selectLastCharFromPhrase)) {
        return -1;
    }
    if (int idx = key.keyListIndex(*config.selectCharFromPhrase); idx >= 0) {
        return idx;
    }
    return std::nullopt;
}

std::string customPhraseIdentity(std::string_view input, std::string_view text,
                                 int order) {
    std::string identity;
    identity.reserve(input.size() + text.size() + 32);
    identity.append(input);
    identity.push_back('\x1f');
    identity.append(text);
    identity.push_back('\x1f');
    identity += std::to_string(order);
    return identity;
}

personalization::InputKind personalizationInputKind(
    libime::PinyinInputKind kind) {
    switch (kind) {
    case libime::PinyinInputKind::Abbreviated:
        return personalization::InputKind::Abbreviated;
    case libime::PinyinInputKind::Mixed:
        return personalization::InputKind::Mixed;
    case libime::PinyinInputKind::Correction:
        return personalization::InputKind::Correction;
    case libime::PinyinInputKind::Full:
    default:
        return personalization::InputKind::Full;
    }
}

personalization::Intent personalizationIntent(libime::PinyinSelectionIntent intent,
                                              libime::PinyinSelectionSource source) {
    if (source == libime::PinyinSelectionSource::Automatic) {
        return personalization::Intent::Passive;
    }
    if (source == libime::PinyinSelectionSource::DefaultAcceptance) {
        return personalization::Intent::Default;
    }
    switch (intent) {
    case libime::PinyinSelectionIntent::ExplicitDefault:
        return personalization::Intent::ActiveDefault;
    case libime::PinyinSelectionIntent::ExplicitAlternative:
        return personalization::Intent::Alternative;
    case libime::PinyinSelectionIntent::Passive:
    default:
        return personalization::Intent::Passive;
    }
}

std::string shuangpinScheme(const PinyinEngineConfig &config) {
    switch (*config.shuangpinProfile) {
    case ShuangpinProfileEnum::Ziranma:
        return "ziranma";
    case ShuangpinProfileEnum::MS:
        return "ms";
    case ShuangpinProfileEnum::Ziguang:
        return "ziguang";
    case ShuangpinProfileEnum::ABC:
        return "abc";
    case ShuangpinProfileEnum::Zhongwenzhixing:
        return "zhongwenzhixing";
    case ShuangpinProfileEnum::PinyinJiajia:
        return "pinyinjiajia";
    case ShuangpinProfileEnum::Xiaohe:
        return "xiaohe";
    case ShuangpinProfileEnum::GB:
        return "gb";
    case ShuangpinProfileEnum::Custom:
        return "custom";
    }
    return "ziranma";
}

uint64_t appendContextHash(uint64_t hash, std::string_view text) {
    for (unsigned char byte : text) {
        hash ^= byte;
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

// Match Android's last-128-code-point left context. Native frontends may also
// expose right context: include all of it so changes beyond the caret break echoes.
std::pair<uint64_t, size_t> commitEchoWindow(std::string_view text, size_t cursor,
                                           std::string_view inserted = {}) {
    std::deque<std::string_view> left;
    auto appendLeft = [&left](std::string_view ch) {
        left.push_back(ch);
        if (left.size() > 128) { left.pop_front(); }
    };
    auto chars = utf8::MakeUTF8CharRange(text);
    auto it = chars.begin();
    for (size_t i = 0; i < cursor; ++i, ++it) { appendLeft(it.view()); }
    auto added = utf8::MakeUTF8CharRange(inserted);
    for (auto ch = added.begin(); ch != added.end(); ++ch) { appendLeft(ch.view()); }
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const auto ch : left) { hash = appendContextHash(hash, ch); }
    hash = appendContextHash(hash, std::string_view("\0", 1));
    for (; it != chars.end(); ++it) { hash = appendContextHash(hash, it.view()); }
    return {hash, left.size()};
}

std::string hashKey(uint64_t hash) {
    constexpr char digits[] = "0123456789abcdef";
    std::string key(16, '0');
    for (size_t i = 0; i < key.size(); ++i) {
        key[key.size() - 1 - i] = digits[hash & 15];
        hash >>= 4;
    }
    return key;
}

std::string profileFingerprint(const libime::ShuangpinProfile &profile) {
    uint64_t hash = UINT64_C(14695981039346656037);
    // Ordered maps serialize the actual mapping, independent of comments,
    // filename or process-specific std::hash implementations.
    for (const auto &[raw, syllables] : profile.table()) {
        hash = appendContextHash(hash, raw);
        hash = appendContextHash(hash, ":");
        for (const auto &[syllable, flags] : syllables) {
            hash = appendContextHash(hash,
                std::to_string(static_cast<int>(syllable.initial())) + "," +
                std::to_string(static_cast<int>(syllable.final())) + "," +
                std::to_string(flags.toInteger()) + ";");
        }
        hash = appendContextHash(hash, "|");
    }
    for (char key : profile.validInitial()) {
        hash = appendContextHash(hash, std::string_view(&key, 1));
    }
    return "custom-" + hashKey(hash);
}

libime::PinyinInputKind combineInputKind(libime::PinyinInputKind a,
                                        libime::PinyinInputKind b) {
    if (a == libime::PinyinInputKind::Correction ||
        b == libime::PinyinInputKind::Correction) {
        return libime::PinyinInputKind::Correction;
    }
    return a == b ? a : libime::PinyinInputKind::Mixed;
}

bool sameLearningFeature(const libime::PinyinCandidateFeature &a,
                         const libime::PinyinCandidateFeature &b) {
    return a.from == b.from && a.to == b.to && a.input == b.input &&
           a.text == b.text && a.encodedPinyin == b.encodedPinyin;
}

// Score and forget enumerate exactly the same supported identities. Parts
// must reconstruct this candidate before local support can affect it.
std::vector<libime::PinyinCandidateFeature> candidateSupportFeatures(
    const libime::PinyinCandidateFeature &feature) {
    std::vector<libime::PinyinCandidateFeature> result{feature};
    const auto &parts = feature.parts;
    if (feature.to < feature.from ||
        feature.input.size() != feature.to - feature.from || parts.empty() ||
        parts.size() > 35) {
        return result;
    }
    size_t position = feature.from;
    std::string input, text, code;
    for (const auto &part : parts) {
        if (part.from != position || part.to <= part.from ||
            part.to > feature.to || part.input.size() != part.to - part.from ||
            part.encodedPinyin.size() != 2 ||
            utf8::lengthValidated(part.text) != 1 || !part.parts.empty()) {
            return result;
        }
        position = part.to;
        input += part.input;
        text += part.text;
        code += part.encodedPinyin;
    }
    if (position != feature.to || input != feature.input ||
        text != feature.text || code != feature.encodedPinyin) {
        return result;
    }
    for (size_t start = 0; start < parts.size(); ++start) {
        libime::PinyinCandidateFeature window;
        window.from = parts[start].from;
        for (size_t end = start; end < parts.size() && end - start < 16; ++end) {
            const auto &part = parts[end];
            window.to = part.to;
            window.input += part.input;
            window.text += part.text;
            window.encodedPinyin += part.encodedPinyin;
            window.kind = end == start ? part.kind
                                      : combineInputKind(window.kind, part.kind);
            if (!sameLearningFeature(window, feature) || window.kind != feature.kind) {
                result.push_back(window);
            }
        }
    }
    return result;
}

} // namespace

void PinyinState::updatePersonalizationPrivacy(bool sensitive) {
    personalizationDisabled_ = sensitive;
    compositionSensitive_ = context_.empty() ? sensitive
                                            : compositionSensitive_ || sensitive;
    if (personalizationBlocked()) {
        clearPersonalizationContext();
    }
}

void PinyinState::clearPersonalizationContext() {
    undoLearning_ = 0;
    undoQueries_.clear();
    commitEvidence_.reset();
    editorHash_.reset();
    surroundingHash_.reset();
    frozenContextHash_.reset();
    // Invalidate an active composition permanently; a later asynchronous
    // snapshot belongs to the next composition and cannot rebind prior spans.
    contextFrozen_ = !context_.empty();
    if (context_.empty()) {
        compositionSensitive_ = false;
    }
    customLearning_.clear();
    context_.clearContextWords();
    // An unreliable editor snapshot invalidates learning context, not the
    // prediction panel. Keep its marker until resetPredict clears both the
    // marker and candidates; otherwise BackSpace can auto-select an orphan.
}

void PinyinState::freezePersonalizationContext() {
    frozenContextHash_ = personalizationBlocked() ? std::nullopt : surroundingHash_;
    contextFrozen_ = true;
}

std::string PinyinState::contextKeyFor(
    size_t from, const std::vector<libime::PinyinCandidateFeature> &parts) const {
    if (personalizationBlocked() || !frozenContextHash_) {
        return {};
    }
    auto hash = *frozenContextHash_;
    size_t position = 0;
    // Resolve left context from exactly the same original input ranges in
    // scoring and observation. Overlapping whole-composition evidence is ignored.
    const auto spans = context_.learningSpans();
    for (const auto &span : spans) {
        const auto &chosen = span.chosen;
        if (chosen.from == position && chosen.to <= from && chosen.to > position) {
            hash = appendContextHash(hash, chosen.text);
            position = chosen.to;
        }
    }
    for (const auto &part : parts) {
        if (part.from == position && part.to <= from && part.to > position) {
            hash = appendContextHash(hash, part.text);
            position = part.to;
        }
    }
    // A gap cannot manufacture selected left context.
    return hashKey(position == from ? hash : *frozenContextHash_);
}

PinyinState::PinyinState(PinyinEngine *engine) : context_(engine->ime()) {
    context_.setMaxSentenceLength(35);

}

void PinyinEngine::initPredict(InputContext *inputContext) {
    auto *state = inputContext->propertyFor(&factory_);
    // clear state no matter what.
    state->predictWords_.reset();
    auto &context = state->context_;
    state->updatePersonalizationPrivacy(inputContext->capabilityFlags().testAny(
        CapabilityFlag::PasswordOrSensitive));
    if (state->personalizationBlocked()) {
        return;
    }
    auto lmState = context.state();
    auto selected = context.selectedWordsWithPinyin();
    if (*config_.keepCurrentContext) {
        context.appendContextWordsWithPinyin(context.selectedWordsWithPinyin());
    }
    if (selected.empty()) {
        return;
    }
    if (!*config_.predictionEnabled) {
        return;
    }

    const auto selectPinyin = context.selectedWordsWithPinyin();

    auto words =
        prediction_.predict(lmState, selected, *config_.predictionSize);
    if (auto candidateList = predictCandidateList(this, words)) {
        auto &inputPanel = inputContext->inputPanel();
        state->predictWords_ = std::move(selected);
        inputPanel.setCandidateList(std::move(candidateList));
    } else {
        return;
    }
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

void PinyinEngine::updatePredict(InputContext *inputContext) {
    inputContext->inputPanel().reset();

    auto *state = inputContext->propertyFor(&factory_);
    state->updatePersonalizationPrivacy(inputContext->capabilityFlags().testAny(
        CapabilityFlag::PasswordOrSensitive));
    if (state->personalizationBlocked()) {
        state->predictWords_.reset();
        return;
    }
    assert(state->predictWords_.has_value());
    if (*config_.keepCurrentContext) {
        state->context_.setContextWordsWithPinyin(*state->predictWords_);
    }
    auto words =
        prediction_.predict(ime_->model()->nullState(), *state->predictWords_,
                            *config_.predictionSize);
    if (auto candidateList = predictCandidateList(this, words)) {
        auto &inputPanel = inputContext->inputPanel();
        inputPanel.setCandidateList(std::move(candidateList));
    } else {
        // Clear if we can't do predict.
        // This help other code to detect whether we are in predict.
        state->predictWords_.reset();
    }
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

#ifdef FCITX_HAS_LUA
std::vector<std::string>
PinyinEngine::luaCandidateTrigger(InputContext *ic,
                                  const std::string &candidateString) {
    std::vector<std::string> result;
    RawConfig arg;
    arg.setValue(candidateString);
    auto ret = imeapi()->call<ILuaAddon::invokeLuaFunction>(
        ic, "candidateTrigger", arg);
    const auto *length = ret.valueByPath("Length");
    try {
        if (length) {
            auto n = std::stoi(*length);
            for (int i = 0; i < n; i++) {
                const auto *candidate = ret.valueByPath(std::to_string(i));
                if (candidate && !candidate->empty()) {
                    result.push_back(*candidate);
                }
            }
        }
    } catch (...) {
    }
    return result;
}
#endif

std::pair<Text, Text> PinyinEngine::preedit(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&factory_);
    PreeditMode mode =
        inputContext->capabilityFlags().test(CapabilityFlag::Preedit)
            ? *config_.preeditMode
            : PreeditMode::No;
    // Use const ref to avoid accidentally change anything.
    const auto &context = state->context_;
    auto preeditWithCursor = context.preeditWithCursor();
    // client preedit can be empty/pinyin/preview depends on config
    Text clientPreedit;
    Text preedit;
    switch (mode) {
    case PreeditMode::ComposingPinyin:
        if (*config_.preeditCursorPositionAtBeginning) {
            clientPreedit.append(
                preeditWithCursor.first.substr(0, preeditWithCursor.second),
                {TextFormatFlag::HighLight, TextFormatFlag::Underline});
            clientPreedit.append(
                preeditWithCursor.first.substr(preeditWithCursor.second),
                TextFormatFlag::Underline);
            clientPreedit.setCursor(0);
        } else {
            clientPreedit.append(preeditWithCursor.first,
                                 TextFormatFlag::Underline);
            clientPreedit.setCursor(preeditWithCursor.second);
        }
        break;
    case PreeditMode::CommitPreview:
        clientPreedit.append(visibleDefaultCommitText(inputContext), TextFormatFlag::Underline);
        if (*config_.preeditCursorPositionAtBeginning) {
            clientPreedit.setCursor(0);
        } else {
            clientPreedit.setCursor(context.selectedSentence().size());
        }
        [[fallthrough]];
    case PreeditMode::No:
        preedit.append(preeditWithCursor.first);
        preedit.setCursor(preeditWithCursor.second);
        break;
    }
    return {std::move(clientPreedit), std::move(preedit)};
}

std::string
PinyinEngine::preeditCommitString(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&factory_);
    // Use const ref to avoid accidentally change anything.
    const auto &context = state->context_;

    const auto &userInput = context.userInput();
    const auto selectedLength = context.selectedLength();

    return context.selectedSentence() +
           userInput.substr(selectedLength,
                            userInput.length() - selectedLength);
}

std::string PinyinEngine::visibleDefaultCommitText(InputContext *ic) const {
    const auto &context = ic->propertyFor(&factory_)->context_;
    const auto list = ic->inputPanel().candidateList();
    if (!list || list->empty()) { return context.sentence(); }
    const auto *bulk = list->toBulk();
    const auto &first = bulk && bulk->totalSize() ? bulk->candidateFromAll(0) : list->candidate(0);
    const auto *candidate = dynamic_cast<const PinyinAbstractCandidateWord *>(&first);
    if (!candidate) { return context.sentence(); }
    const auto end = std::min(context.size(), context.selectedLength() + candidate->selectLength());
    return context.selectedSentence() + first.text().toString() + context.userInput().substr(end);
}

void PinyinEngine::syncLearnedPhrases() {
    if (!learnedPhraseDict_) { return; }
    std::vector<std::pair<std::string, std::string>> entries;
    for (const auto &q : preferences_->learnedPhrases()) {
        try {
            entries.emplace_back(libime::PinyinEncoder::decodeFullPinyin(q.encodedPinyin), q.text);
        } catch (const std::exception &) { continue; }
    }
    std::sort(entries.begin(), entries.end());
    entries.erase(std::unique(entries.begin(), entries.end()), entries.end());
    if (entries == learnedPhraseEntries_) { return; }
    ime_->dict()->clear(learnedPhraseDict_);
    for (const auto &[py, text] : entries) {
        ime_->dict()->addWord(learnedPhraseDict_, py, text);
    }
    learnedPhraseEntries_ = std::move(entries);
}

std::vector<libime::HistoryBigram::WordWithCode> PinyinEngine::collectAdjacentCommit(
    InputContext *ic, const std::optional<personalization::Query> &query,
    std::vector<personalization::CompositionObservation> &compositions) {
    auto *state = ic->propertyFor(&factory_);
    const auto &surrounding = ic->surroundingText();
    const auto length = utf8::lengthValidated(surrounding.text());
    auto reliable = [](const personalization::Query &q) {
        const auto n = utf8::lengthValidated(q.text);
        if (n == utf8::INVALID_LENGTH || !n || n > 8 ||
            q.encodedPinyin.size() != 2 * n || q.kind == personalization::InputKind::Correction) { return false; }
        for (const auto ch : utf8::MakeUTF8CharRange(q.text)) {
            const auto cp = ch;
            if (!((cp >= 0x3400 && cp <= 0x9fff) || (cp >= 0x20000 && cp <= 0x323af))) { return false; }
        }
        return true;
    };
    if (!query || !reliable(*query) || state->personalizationBlocked() ||
        !state->editorHash_ || !surrounding.isValid() ||
        !ic->capabilityFlags().test(CapabilityFlag::SurroundingText) ||
        length == utf8::INVALID_LENGTH || surrounding.cursor() != surrounding.anchor() ||
        surrounding.cursor() > length) {
        state->commitEvidence_.reset();
        return {};
    }
    std::vector<libime::HistoryBigram::WordWithCode> history;
    const auto currentWindow = commitEchoWindow(surrounding.text(), surrounding.cursor());
    if (state->commitEvidence_ && state->commitEvidence_->confirmed) {
        const auto &previous = *state->commitEvidence_;
        if (previous.expectedHash == *state->editorHash_ &&
            previous.expectedHash == currentWindow.first &&
            previous.expectedCursor == currentWindow.second &&
            previous.query.scheme == query->scheme) {
            auto joined = previous.query;
            joined.input += query->input;
            joined.text += query->text;
            joined.encodedPinyin += query->encodedPinyin;
            if (joined.kind != query->kind) { joined.kind = personalization::InputKind::Mixed; }
            if (reliable(joined)) {
                history = {{previous.query.text, previous.query.encodedPinyin},
                           {query->text, query->encodedPinyin}};
                compositions.push_back({std::move(joined), personalization::CompositionOrigin::AdjacentCommits});
            }
        }
    }
    const auto expected = commitEchoWindow(surrounding.text(), surrounding.cursor(), query->text);
    state->commitEvidence_ = PinyinState::CommitEvidence{
        *query, expected.first, expected.second, false};
    return history;
}

void PinyinEngine::learnPrediction(InputContext *ic, const std::string &text) {
    auto *state = ic->propertyFor(&factory_);
    state->updatePersonalizationPrivacy(ic->capabilityFlags().testAny(CapabilityFlag::PasswordOrSensitive));
    // The prediction API supplies text only, not a verified reading.
    state->commitEvidence_.reset();
    if (state->personalizationBlocked() ||
        state->selectionSource_ != libime::PinyinSelectionSource::DirectSelection) { return; }
    std::vector<libime::HistoryBigram::WordWithCode> words;
    if (state->predictWords_) { words = *state->predictWords_; }
    words.push_back({text, ""});
    ime_->model()->history().addWithCode(words);
}

void PinyinEngine::updatePreedit(InputContext *inputContext) const {
    auto &inputPanel = inputContext->inputPanel();
    auto [clientPreedit, preedit] = this->preedit(inputContext);
    inputPanel.setClientPreedit(clientPreedit);
    inputPanel.setPreedit(preedit);
}

void PinyinEngine::updatePuncPreedit(InputContext *inputContext) const {
    auto candidateList = inputContext->inputPanel().candidateList();

    if (inputContext->capabilityFlags().test(CapabilityFlag::Preedit)) {
        if (candidateList->cursorIndex() >= 0) {
            Text preedit;

            const auto &candidate =
                candidateList->candidate(candidateList->cursorIndex());
            if (const auto *puncCandidate =
                    dynamic_cast<const PinyinPunctuationCandidateWord *>(
                        &candidate)) {
                preedit.append(puncCandidate->word());
            }

            preedit.setCursor(preedit.textLength());
            inputContext->inputPanel().setClientPreedit(preedit);
        }
        inputContext->updatePreedit();
    }
}

void PinyinEngine::updatePuncCandidate(
    InputContext *inputContext, const std::string &original,
    const std::vector<std::string> &candidates) const {
    inputContext->inputPanel().reset();
    auto *state = inputContext->propertyFor(&factory_);
    auto puncCandidateList = std::make_unique<CommonCandidateList>();
    puncCandidateList->setPageSize(*config_.pageSize);
    puncCandidateList->setCursorPositionAfterPaging(
        CursorPositionAfterPaging::ResetToFirst);
    for (const auto &result : candidates) {
        puncCandidateList->append<PinyinPunctuationCandidateWord>(
            this, result, original == result);
    }
    puncCandidateList->setCursorIncludeUnselected(false);
    puncCandidateList->setCursorKeepInSamePage(false);
    puncCandidateList->setGlobalCursorIndex(0);
    puncCandidateList->setSelectionKey(selectionKeys_);
    state->mode_ = PinyinMode::Punctuation;
    inputContext->inputPanel().setCandidateList(std::move(puncCandidateList));
    updatePuncPreedit(inputContext);
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

void PinyinEngine::updateUI(InputContext *inputContext) {
    auto *state = inputContext->propertyFor(&factory_);
    state->updatePersonalizationPrivacy(inputContext->capabilityFlags().testAny(
        CapabilityFlag::PasswordOrSensitive));
    if (state->mode_ == PinyinMode::StrokeFilter) {
        resetStroke(inputContext);
    }
    inputContext->inputPanel().reset();
    // Use const ref to avoid accidentally change anything.
    const auto &context = state->context_;
    if (context.selected()) {
        state->undoLearning_ = 0;
        state->undoQueries_.clear();
        auto sentence = context.sentence();
        if (!state->personalizationBlocked()) {
            auto spans = context.selectionSnapshots();
            const bool active = std::any_of(spans.begin(), spans.end(), [](const auto &span) {
                return span.source == libime::PinyinSelectionSource::DirectSelection &&
                       !span.chosen.encodedPinyin.empty();
            });
            std::vector<personalization::Observation> observations;
            observations.reserve(spans.size());
            for (const auto &span : spans) {
                personalization::Query query;
                query.input = span.chosen.input;
                query.text = span.chosen.text;
                query.encodedPinyin = span.chosen.encodedPinyin;
                query.kind = personalizationInputKind(span.chosen.kind);
                query.scheme = preferenceScheme(context.useShuangpin());
                query.contextKey = state->contextKeyFor(span.chosen.from);
                auto intent = span.intent;
                if (span.chosen.encodedPinyin.empty()) {
                    intent = libime::PinyinSelectionIntent::Passive;
                    auto custom = std::find_if(state->customLearning_.rbegin(),
                        state->customLearning_.rend(), [&span](const auto &entry) {
                            return sameLearningFeature(entry.chosen, span.chosen);
                        });
                    if (custom != state->customLearning_.rend()) {
                        query = {custom->chosen.input, custom->chosen.text,
                            custom->chosen.encodedPinyin, preferenceScheme(context.useShuangpin()),
                            personalizationInputKind(custom->chosen.kind), query.contextKey};
                        intent = custom->intent;
                    }
                }
                observations.push_back(
                    {std::move(query), personalizationIntent(intent, span.source)});
            }
            if (!context.useShuangpin() ||
                *config_.shuangpinProfile != ShuangpinProfileEnum::Custom ||
                customShuangpinValid_) {
                std::vector<personalization::CompositionObservation> compositions;
                if (auto whole = context.completedComposition()) {
                    compositions.push_back({{whole->input, whole->text, whole->encodedPinyin,
                        preferenceScheme(context.useShuangpin()), personalizationInputKind(whole->kind),
                        state->contextKeyFor(0)}, personalization::CompositionOrigin::SameComposition});
                }
                std::optional<personalization::Query> committed;
                if (active && spans.size() == 1 && spans[0].chosen.text == sentence &&
                    spans[0].chosen.kind != libime::PinyinInputKind::Correction) {
                    committed = observations[0].query;
                } else if (!compositions.empty()) {
                    committed = compositions[0].query;
                }
                const auto adjacentHistory = collectAdjacentCommit(inputContext, committed, compositions);
                state->undoLearning_ = preferences_->observe(observations, compositions);
                if (state->undoLearning_ && active) {
                    if (!adjacentHistory.empty()) { ime_->model()->history().addWithCode(adjacentHistory); }
                    else { state->context_.learn(libime::PinyinLearnOptions{false, true}); }
                }
                syncLearnedPhrases();
                if (state->undoLearning_) {
                    for (const auto &o : observations) {
                        if ((o.intent == personalization::Intent::Alternative ||
                             o.intent == personalization::Intent::ActiveDefault) &&
                            preferences_->rank(o.query).count) {
                            state->undoQueries_.push_back(o.query);
                        }
                    }
                }
                if (state->undoLearning_) {
                    for (const auto &composition : compositions) {
                        if (preferences_->rank(composition.query).count) {
                            state->undoQueries_.push_back(composition.query);
                        }
                    }
                }
                savePreferences();
            }
        }
        if (!state->undoLearning_) { state->commitEvidence_.reset(); }
        inputContext->commitString(sentence);
        lastLearning_ = state->undoLearning_;
        inputContext->updatePreedit();
        inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
        initPredict(inputContext);
        state->context_.clear();
        state->compositionSensitive_ = false;
        state->customLearning_.clear();
        state->frozenContextHash_.reset();
        state->contextFrozen_ = false;
        state->navigated_ = false;
        return;
    }

    do {
        if (context.userInput().empty()) {
            state->compositionSensitive_ = false;
            state->customLearning_.clear();
            state->frozenContextHash_.reset();
            state->contextFrozen_ = false;
            break;
        }
        const auto activeSpans = context.selectionSnapshots();
        std::erase_if(state->customLearning_, [&activeSpans](const auto &entry) {
            return std::none_of(activeSpans.begin(), activeSpans.end(),
                [&entry](const auto &span) {
                    return sameLearningFeature(entry.chosen, span.chosen);
                });
        });
        // Update Preedit.
        updatePreedit(inputContext);
        auto &inputPanel = inputContext->inputPanel();
        // Update candidate
        const auto &pinyinCandidates = context.candidatesToCursor();
        if (pinyinCandidates.empty()) {
            break;
        }

        // Setup candidate list.
        auto candidateList = std::make_unique<PinyinCandidateList>();
        candidateList->setPageSize(*config_.pageSize);
        candidateList->setCursorPositionAfterPaging(
            CursorPositionAfterPaging::ResetToFirst);

        // Precompute some values.
        const auto selectedLength = context.selectedLength();
        const auto selectedSentence = context.selectedSentence();

        const bool fullResult = (context.cursor() == context.size() ||
                                 context.cursor() == context.selectedLength());

        const auto pyLength = context.cursor() > selectedLength
                                  ? context.cursor() - selectedLength
                                  : std::string::npos;
        const auto pyBeforeCursor =
            context.userInput().substr(selectedLength, pyLength);

        std::unordered_map<std::string,
                           std::unique_ptr<PinyinAbstractCandidateWord>>
            customCandidateMap;
        /// Create custom phrase candidate {{{
        do {
            const auto *results = customPhrase_.lookup(pyBeforeCursor);
            if (!results) {
                break;
            }
            for (const auto &result : *results) {
                if (result.order() <= 0) {
                    continue;
                }
                auto phrase =
                    result.evaluate([this, inputContext](std::string_view key) {
                        return evaluateCustomPhrase(inputContext, key);
                    });
                if (customCandidateMap.contains(phrase)) {
                    continue;
                }
                std::string customPhrase =
                    result.isDynamic() ? result.value() : phrase;
                libime::PinyinCandidateFeature feature;
                feature.input = pyBeforeCursor;
                std::transform(feature.input.begin(), feature.input.end(),
                    feature.input.begin(), [](unsigned char c) {
                        return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
                    });
                feature.text = phrase;
                feature.kind = libime::PinyinInputKind::Full;
                feature.from = selectedLength;
                feature.to = selectedLength + pyBeforeCursor.size();
                feature.originalOrder = customCandidateMap.size();

                // Use the actual input-kind classification for this range;
                // an unencoded custom phrase must query the identity it learns.
                for (size_t idx = 0; idx < pinyinCandidates.size(); ++idx) {
                    const auto native = context.candidateFeatureToCursor(idx);
                    if (native.from == feature.from && native.to == feature.to) {
                        feature.input = native.input;
                        feature.kind = native.kind;
                        feature.spellingTier = native.spellingTier;
                        if (native.encodedPinyin.size() == 2 &&
                            utf8::lengthValidated(phrase) != 1) {
                            feature.spellingTier = 1;
                        }
                        break;
                    }
                }
                const bool manuallyPinned =
                    preferences_->isManualPinned(pyBeforeCursor, phrase);
                const bool isTemplate = customPhraseTemplateIdentities_.contains(
                    customPhraseIdentity(pyBeforeCursor, phrase, result.order()));
                auto custom = std::make_unique<CustomPhraseCandidateWord>(
                    this, pyBeforeCursor.size(),
                    CandidateOrder{manuallyPinned ? 0 : result.order() - 1,
                                   customCandidateMap.size()},
                    phrase, std::move(customPhrase), std::move(feature));
                custom->setSoftTemplate(isTemplate && !manuallyPinned);
                custom->setManualPin(manuallyPinned);
                customCandidateMap.emplace(phrase, std::move(custom));
            }
        } while (false);
        /// }}}

        /// Create cloud candidate. {{{
        if (*config_.cloudPinyinEnabled && cloudpinyin() &&
            !state->personalizationBlocked() &&
            fullResult) {
            using namespace std::placeholders;
            auto fullPinyin = context.useShuangpin()
                                  ? context.candidateFullPinyin(0)
                                  : context.userInput().substr(selectedLength);
            auto cand = std::make_unique<CustomCloudPinyinCandidateWord>(
                this, fullPinyin, selectedSentence, inputContext,
                [this](InputContext *ic, const std::string &selected,
                       const std::string &word) {
                    cloudPinyinSelected(ic, selected, word);
                },
                CandidateOrder{*config_.cloudPinyinIndex - 1,
                               customCandidateMap.size()});
            if (!cand->filled() ||
                (!cand->word().empty() &&
                 !customCandidateMap.contains(cand->word()) &&
                 !context.candidatesToCursorSet().contains(cand->word()))) {
                customCandidateMap.emplace(cand->word(), std::move(cand));
            }
        }
        /// }}}

        /// Create spell candidate {{{
        auto [parsedPy, parsedPyCursor] = state->context_.preeditWithCursor(
            libime::PinyinPreeditMode::RawText);
        if (*config_.spellEnabled && spell() &&
            parsedPyCursor >= selectedSentence.size() &&
            selectedLength <= context.cursor()) {
            auto [hasUpper, engNess] =
                englishNess(parsedPy, context.useShuangpin());
            if (engNess) {
                parsedPyCursor -= selectedSentence.length();
                parsedPy = parsedPy.substr(
                    selectedSentence.size(),
                    parsedPyCursor > selectedSentence.length()
                        ? parsedPyCursor - selectedSentence.length()
                        : std::string::npos);
                auto results = spell()->call<ISpell::hintWithProvider>(
                    "en", SpellProvider::Custom, pyBeforeCursor, engNess);

                // Our hint doesn't work well with mixed case, so, always put a
                // word as is.
                if (hasUpper && !pyBeforeCursor.empty()) {
                    if (std::find(results.begin(), results.end(),
                                  pyBeforeCursor) == results.end()) {
                        if (!charutils::isupper(pyBeforeCursor[0])) {
                            results.insert(results.begin(), pyBeforeCursor);
                        } else {
                            results.push_back(pyBeforeCursor);
                        }
                    }
                }

                int position = hasUpper ? 0 : 2;
                for (const auto &result : results) {
                    if (customCandidateMap.contains(result)) {
                        continue;
                    }
                    auto candidate = std::make_unique<SpellCandidateWord>(
                        this, result, pyBeforeCursor.size(),
                        CandidateOrder{static_cast<size_t>(position), customCandidateMap.size()});
                    position = hasUpper ? position + 1 : position == 2 ? 5 : position + 1;
                    auto feature = context.candidateFeatureToCursor(0);
                    feature.from = selectedLength;
                    feature.to = selectedLength + pyBeforeCursor.size();
                    feature.input = pyBeforeCursor;
                    feature.text = result;
                    feature.encodedPinyin.clear();
                    feature.parts.clear();
                    candidate->setCandidateFeature(std::move(feature));
                    candidate->setFixedSpelling(hasUpper);
                    customCandidateMap.emplace(result, std::move(candidate));
                }
            }
        }
        /// }}}

        /// Create stroke candidate {{{
        if (*config_.strokeCandidateEnabled && pinyinhelper() &&
            context.selectedLength() == 0 && fullResult &&
            isStroke(context.userInput())) {
            int limit = (context.userInput().size() + 4) / 5;
            limit = std::min(limit, 3);
            auto results = pinyinhelper()->call<IPinyinHelper::lookupStroke>(
                context.userInput(), limit);

            int strokeCandsPos =
                *config_.pageSize - static_cast<int>(results.size());
            if (strokeCandsPos < 0) {
                strokeCandsPos = *config_.pageSize - 1;
            }
            for (auto &result : results) {
                utf8::getChar(result.first);
                auto py = pinyinhelper()->call<IPinyinHelper::lookup>(
                    utf8::getChar(result.first));
                auto pystr = stringutils::join(py, " ");
                customCandidateMap.try_emplace(
                    result.first,
                    std::make_unique<StrokeCandidateWord>(
                        this, result.first, pystr, context.userInput().size(),
                        CandidateOrder{strokeCandsPos++,
                                       customCandidateMap.size()}));
            }
        }
        /// }}}

        const auto candidateCompare = [](const auto &lhs, const auto &rhs) {
            if (lhs->manualPin() != rhs->manualPin()) {
                return lhs->manualPin();
            }
            return lhs->sortOrder() < rhs->sortOrder();
        };

        // Save the middle point for inplace_merge.
        std::vector<std::unique_ptr<PinyinAbstractCandidateWord>> candidates;
        std::unordered_map<std::string,
                           std::vector<PinyinCandidateWord *>>
            candidateSet;

        for (size_t idx = 0; idx < pinyinCandidates.size(); ++idx) {
            const auto &candidate = pinyinCandidates[idx];
            auto candidateString = candidate.toString();
            auto iter = customCandidateMap.find(candidateString);
            const bool matchesCustom = iter != customCandidateMap.end() &&
                iter->second->selectLength() ==
                    candidate.sentence().back()->to()->index() &&
                dynamic_cast<CustomPhraseCandidateWord *>(iter->second.get());
            const bool fixedCustom = matchesCustom && !iter->second->softTemplate();
            CandidateOrder order = fixedCustom ? iter->second->sortOrder()
                                               : CandidateOrder{idx, customCandidateMap.size()};
            auto pinyinCandidate = std::make_unique<PinyinCandidateWord>(
                this, inputContext, Text(std::move(candidateString)),
                candidate.sentence().back()->to()->index(), idx, order);
            candidateSet[pinyinCandidate->text().toString()].push_back(
                pinyinCandidate.get());
            if (matchesCustom) {
                pinyinCandidate->setCustomPhrase();
                pinyinCandidate->setManualPin(iter->second->manualPin());
                pinyinCandidate->setSoftTemplate(iter->second->softTemplate());
            }
            if (fixedCustom) {
                iter->second = std::move(pinyinCandidate);
            } else {
                candidates.push_back(std::move(pinyinCandidate));
                if (matchesCustom) {
                    // Same text and range uses the decoder's true rank and idx.
                    customCandidateMap.erase(iter);
                }
            }
        }
        for (const auto &[_, candidates] : candidateSet) {
            for (auto *candidate : candidates | std::views::drop(1)) {
                candidate->setPinyinInComment();
            }
        }
        // Keep the decoder's complete/prefix groups and native permutation.
        // Only custom-only templates participate in a bounded score insertion.
        std::vector<std::pair<double, std::unique_ptr<PinyinAbstractCandidateWord>>> soft;
        for (auto iter = customCandidateMap.begin(); iter != customCandidateMap.end();) {
            if (!iter->second->softTemplate() || !iter->second->candidateFeature()) {
                ++iter;
                continue;
            }
            auto &custom = *iter->second;
            auto &feature = *custom.candidateFeature();
            double anchor = -std::numeric_limits<double>::max();
            for (size_t idx = 0; idx < pinyinCandidates.size(); ++idx) {
                const auto native = context.candidateFeatureToCursor(idx);
                if (native.from == feature.from && native.to == feature.to &&
                    std::isfinite(native.baseScore)) {
                    anchor = native.baseScore;
                    break;
                }
            }
            const double rankScore = anchor - 4.0 + 2.0 / (custom.order() + 1.0);
            soft.emplace_back(rankScore, std::move(iter->second));
            iter = customCandidateMap.erase(iter);
        }
        std::stable_sort(soft.begin(), soft.end(), [](const auto &a, const auto &b) {
            if (a.first != b.first) {
                return a.first > b.first;
            }
            return a.second->sortOrder() < b.second->sortOrder();
        });
        std::unordered_map<const PinyinAbstractCandidateWord *, CandidateOrder> nativeAnchors;
        std::unordered_map<const PinyinAbstractCandidateWord *, double> softScores;
        for (const auto &native : candidates) {
            // Store the original rank, before matching fixed natives were removed.
            const auto *py = static_cast<const PinyinCandidateWord *>(native.get());
            nativeAnchors.emplace(native.get(),
                CandidateOrder{static_cast<size_t>(py->candidateIndex()),
                               std::numeric_limits<size_t>::max()});
        }
        for (auto &[rankScore, custom] : soft) {
            const auto &feature = *custom->candidateFeature();
            auto position = candidates.end();
            CandidateOrder anchor{pinyinCandidates.size(),
                                  std::numeric_limits<size_t>::max()};
            // With no native left in this group, still insert before prefixes.
            for (auto iter = candidates.begin(); iter != candidates.end(); ++iter) {
                const auto &other = (*iter)->candidateFeature();
                if (other && other->from == feature.from && other->to < feature.to) {
                    position = iter;
                    anchor = nativeAnchors.at(iter->get());
                    break;
                }
            }
            // Compare all entries in the consumption group, including softs
            // already inserted. Equal scores stay after earlier soft entries.
            for (auto iter = candidates.begin(); iter != candidates.end(); ++iter) {
                const auto &other = (*iter)->candidateFeature();
                if (!other || other->from != feature.from || other->to != feature.to) {
                    continue;
                }
                const auto priorSoft = softScores.find(iter->get());
                if (!(*iter)->isPinyinCandidate() && priorSoft == softScores.end()) {
                    continue;
                }
                const double otherScore = priorSoft != softScores.end()
                    ? priorSoft->second
                    : other->baseScore;
                position = std::next(iter);
                anchor = nativeAnchors.at(iter->get());
                if (softTemplateBefore(feature.spellingTier, rankScore,
                                       other->spellingTier, otherScore)) {
                    position = iter;
                    break;
                }
                if ((*iter)->isPinyinCandidate()) {
                    ++anchor.first;
                }
            }
            nativeAnchors.emplace(custom.get(), anchor);
            softScores.emplace(custom.get(), rankScore);
            candidates.insert(position, std::move(custom));
        }
        // Fixed user positions (including explicit pins) are merged last.
        std::vector<std::unique_ptr<PinyinAbstractCandidateWord>> fixed;
        for (auto &[_, candidate] : customCandidateMap) {
            fixed.push_back(std::move(candidate));
        }
        std::stable_sort(fixed.begin(), fixed.end(), candidateCompare);
        // Merge against original native rank anchors, never compressed vector
        // offsets. At a shared anchor fixed candidates precede automatic softs.
        auto fixedPosition = candidates.begin();
        for (auto &candidate : fixed) {
            while (fixedPosition != candidates.end() &&
                   nativeAnchors.at(fixedPosition->get()) < candidate->sortOrder()) {
                ++fixedPosition;
            }
            fixedPosition = std::next(candidates.insert(fixedPosition, std::move(candidate)));
        }

        // Snapshot belongs to this list, and follows its final visible first item.
        for (auto &candidate : candidates) {
            candidate->setShownDefault(candidateList->shownDefault);
        }

        // Apply the candidate to candidate generation.
        for (auto &candidatePtr : candidates) {
            // Candidate pointer shall still valid here.
            auto *candidate = candidatePtr.get();
            auto candidateString = candidate->text().toString();

            std::vector<std::string> luaExtraCandidates;
#ifdef FCITX_HAS_LUA
            // Only trigger lua for top N candidates to avoid too much overhead.
            if (candidate->order() <
                    std::max<size_t>(*config_.nbest, *config_.pageSize) &&
                imeapi()) {
                luaExtraCandidates =
                    luaCandidateTrigger(inputContext, candidateString);
            }
#endif

            // use candidateString before it is moved.
            const std::vector<std::string> *symbols = nullptr;
            if (*config_.symbolsEnabled) {
                symbols = symbols_.lookup(candidateString);
            }

            candidateList->append(std::move(candidatePtr));
            for (auto &extraCandidate : luaExtraCandidates) {
                candidateList->append<LuaCandidateWord>(
                    this, candidate->selectLength(), std::move(extraCandidate));
            }

            if (symbols) {
                std::string encodedPinyin;
                int pinyinCandidateIndex = -1;
                if (candidate->isPinyinCandidate()) {
                    auto *pinyinCandidate =
                        static_cast<PinyinCandidateWord *>(candidate);
                    pinyinCandidateIndex = pinyinCandidate->candidateIndex();
                    encodedPinyin = getEncodedPinyin(
                        pinyinCandidates[pinyinCandidateIndex]);
                }
                for (const auto &symbol : *symbols) {
                    const bool isFull =
                        candidate->selectLength() == pyBeforeCursor.size();
                    candidateList->append<SymbolCandidateWord>(
                        this, symbol, encodedPinyin, candidate->selectLength(),
                        isFull, pinyinCandidateIndex);
                }
            }
        }

        candidateList->setSelectionKey(selectionKeys_);
        if (!candidateList->empty()) {
            candidateList->setGlobalCursorIndex(0);
        }
        candidateList->setActionableImpl(
            std::make_unique<PinyinActionableCandidateList>(this,
                                                            inputContext));
        candidateList->setTabbedImpl(
            std::make_unique<PinyinTabbedCandidateList>(this, inputContext,
                                                        candidateList.get()));
        if (!state->personalizationBlocked() &&
            (!context.useShuangpin() ||
             *config_.shuangpinProfile != ShuangpinProfileEnum::Custom ||
             customShuangpinValid_)) {
            std::vector<personalization::RankCandidate> ranking;
            std::map<std::tuple<size_t, size_t, libime::PinyinInputKind, unsigned>, size_t> boundaries;
            for (int i = 0; i < candidateList->totalSize(); ++i) {
                const auto *candidate = dynamic_cast<const PinyinAbstractCandidateWord *>(
                    &candidateList->candidateFromAll(i));
                personalization::RankCandidate item;
                item.fixed = !candidate || !candidate->candidateFeature() ||
                    candidate->manualPin() || candidate->fixedSpelling() ||
                    (candidate->isCustomPhrase() && !candidate->softTemplate());
                if (!item.fixed) {
                    const auto &f = *candidate->candidateFeature();
                    item.query = {f.input, f.text, f.encodedPinyin,
                        preferenceScheme(context.useShuangpin()),
                        personalizationInputKind(f.kind), {}};
                    auto key = std::make_tuple(f.from, f.to, f.kind, f.spellingTier);
                    item.boundary = boundaries.emplace(key, boundaries.size()).first->second;
                }
                ranking.push_back(std::move(item));
            }
            const auto order = personalization::rankCandidates(ranking, *preferences_);
            std::vector<size_t> current(order.size());
            for (size_t i = 0; i < current.size(); ++i) { current[i] = i; }
            for (size_t i = 0; i < order.size(); ++i) {
                auto found = std::find(current.begin() + i, current.end(), order[i]);
                const size_t from = std::distance(current.begin(), found);
                if (from != i) {
                    candidateList->move(static_cast<int>(from), static_cast<int>(i));
                    std::rotate(current.begin() + i, found, found + 1);
                }
            }
        }
        candidateList->refreshShownDefault();
        if (!candidateList->empty()) { candidateList->setGlobalCursorIndex(0); }
        state->navigated_ = false;
        inputPanel.setCandidateList(std::move(candidateList));
        updatePreedit(inputContext);
    } while (0);
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

std::string PinyinEngine::evaluateCustomPhrase(InputContext *inputContext,
                                               std::string_view key) {
    FCITX_UNUSED(inputContext);
    auto result = CustomPhrase::builtinEvaluator(key);
    if (!result.empty()) {
        return result;
    }

#ifdef FCITX_HAS_LUA
    if (key.starts_with("lua:")) {
        RawConfig config;
        auto ret = imeapi()->call<ILuaAddon::invokeLuaFunction>(
            inputContext, std::string(key.substr(4)), config);
        if (!ret.value().empty()) {
            return ret.value();
        }
    }
#endif
    return "";
}

PinyinEngine::PinyinEngine(Instance *instance)
    : instance_(instance),
      factory_([this](InputContext &) { return new PinyinState(this); }),
      worker_(instance->eventDispatcher()) {
    ime_ = std::make_unique<libime::PinyinIME>(
        std::make_unique<libime::PinyinDictionary>(),
        std::make_unique<libime::UserLanguageModel>(
            libime::DefaultLanguageModelResolver::instance()
                .languageModelFileForLanguage("zh_CN")));

    const auto &standardPath = StandardPaths::global();
    auto systemDictFile =
        standardPath.open(StandardPathsType::Data, "libime/sc.dict");
    if (systemDictFile.isValid()) {
        IFDStreamBuf buffer(systemDictFile.fd());
        std::istream in(&buffer);
        ime_->dict()->load(libime::PinyinDictionary::SystemDict, in,
                           libime::PinyinDictFormat::Binary);
    } else {
        ime_->dict()->load(libime::PinyinDictionary::SystemDict,
                           LIBIME_INSTALL_PKGDATADIR "/sc.dict",
                           libime::PinyinDictFormat::Binary);
    }
    prediction_.setUserLanguageModel(ime_->model());
    prediction_.setPinyinDictionary(ime_->dict());

    preferences_ = std::make_unique<personalization::PreferenceStore>();
    do {
        auto file = StandardPaths::global().open(
            StandardPathsType::PkgData, "pinyin/user.preferences",
            StandardPathsMode::User);
        if (!file.isValid()) {
            break;
        }
        try {
            IFDStreamBuf buffer(file.fd());
            std::istream in(&buffer);
            std::string bytes;
            char chunk[4096];
            while (in.read(chunk, sizeof(chunk)) || in.gcount()) {
                bytes.append(chunk, static_cast<size_t>(in.gcount()));
                if (bytes.size() > 12 * 1024 * 1024) { break; }
            }
            std::istringstream parsed(bytes);
            if (bytes.size() > 12 * 1024 * 1024 || !preferences_->load(parsed)) {
                preferencesWriteProtected_ = true;
                PINYIN_ERROR() << "Failed to load pinyin preferences.";
            } else if (preferences_->needsLegacyBackup()) {
                legacyPreferences_ = std::move(bytes);
            }
        } catch (const std::exception &e) {
            preferencesWriteProtected_ = true;
            PINYIN_ERROR() << "Failed to load pinyin preferences: " << e.what();
        }
    } while (false);

    do {
        auto file =
            standardPath.open(StandardPathsType::PkgData, "pinyin/user.dict");

        if (!file.isValid()) {
            break;
        }

        try {
            IFDStreamBuf buffer(file.fd());
            std::istream in(&buffer);
            ime_->dict()->load(libime::PinyinDictionary::UserDict, in,
                               libime::PinyinDictFormat::Binary);
        } catch (const std::exception &e) {
            PINYIN_ERROR() << "Failed to load pinyin dict: " << e.what();
        }
    } while (0);
    do {
        auto file =
            standardPath.open(StandardPathsType::PkgData, "pinyin/user.history",
                              StandardPathsMode::User);

        try {
            IFDStreamBuf buffer(file.fd());
            std::istream in(&buffer);
            ime_->model()->load(in);
        } catch (const std::exception &e) {
            PINYIN_ERROR() << "Failed to load pinyin history: " << e.what();
        }
    } while (0);

    ime_->setScoreFilter(1);
    loadBuiltInDict();
    learnedPhraseDict_ = ime_->dict()->dictSize();
    ime_->dict()->addEmptyDict();
    syncLearnedPhrases();
    reloadConfig();
    loadExtraDict();
    loadCustomPhraseTemplates();
    loadCustomPhrase();
    instance_->inputContextManager().registerProperty("pinyinState", &factory_);
    KeySym syms[] = {
        FcitxKey_1, FcitxKey_2, FcitxKey_3, FcitxKey_4, FcitxKey_5,
        FcitxKey_6, FcitxKey_7, FcitxKey_8, FcitxKey_9, FcitxKey_0,
    };

    KeyStates states;
    for (auto sym : syms) {
        selectionKeys_.emplace_back(sym, states);
    }

    KeySym numpadsyms[] = {
        FcitxKey_KP_1, FcitxKey_KP_2, FcitxKey_KP_3, FcitxKey_KP_4,
        FcitxKey_KP_5, FcitxKey_KP_6, FcitxKey_KP_7, FcitxKey_KP_8,
        FcitxKey_KP_9, FcitxKey_KP_0,
    };

    KeyStates numpadStates;
    for (auto sym : numpadsyms) {
        numpadSelectionKeys_.emplace_back(sym, numpadStates);
    }

    predictionAction_.setShortText(*config_.predictionEnabled
                                       ? _("Prediction Enabled")
                                       : _("Prediction Disabled"));
    predictionAction_.setLongText(_("Show prediction words"));
    predictionAction_.setIcon(*config_.predictionEnabled
                                  ? "fcitx-remind-active"
                                  : "fcitx-remind-inactive");
    predictionAction_.connect<SimpleAction::Activated>(
        [this](InputContext *ic) {
            config_.predictionEnabled.setValue(!(*config_.predictionEnabled));
            predictionAction_.setShortText(*config_.predictionEnabled
                                               ? _("Prediction Enabled")
                                               : _("Prediction Disabled"));
            predictionAction_.setIcon(*config_.predictionEnabled
                                          ? "fcitx-remind-active"
                                          : "fcitx-remind-inactive");
            predictionAction_.update(ic);
        });
    instance_->userInterfaceManager().registerAction("pinyin-prediction",
                                                     &predictionAction_);
    event_ = instance_->watchEvent(
        EventType::InputContextKeyEvent, EventWatcherPhase::PreInputMethod,
        [this](Event &event) {
            auto &keyEvent = static_cast<KeyEvent &>(event);
            auto *inputContext = keyEvent.inputContext();
            const auto *entry = instance_->inputMethodEntry(inputContext);
            if (!entry || entry->addon() != "pinyin") {
                return;
            }
            handle2nd3rdSelection(keyEvent);
        });

    for (auto type : {EventType::InputContextCommitString,
                      EventType::InputContextCommitStringWithCursor}) {
        contextEvents_.push_back(instance_->watchEvent(
            type, EventWatcherPhase::PreInputMethod,
            [this](Event &) { lastLearning_ = 0; }));
    }
    for (auto type : {EventType::InputContextSurroundingTextUpdated,
                      EventType::InputContextFocusIn,
                      EventType::InputContextFocusOut,
                      EventType::InputContextCapabilityAboutToChange,
                      EventType::InputContextCapabilityChanged}) {
        contextEvents_.push_back(instance_->watchEvent(
            type, EventWatcherPhase::PreInputMethod, [this, type](Event &event) {
                auto *ic = static_cast<InputContextEvent &>(event).inputContext();
                auto *state = ic->propertyFor(&factory_);
                bool sensitive = ic->capabilityFlags().testAny(
                    CapabilityFlag::PasswordOrSensitive);
                if (type == EventType::InputContextCapabilityChanged ||
                    type == EventType::InputContextCapabilityAboutToChange) {
                    const auto &capability = static_cast<CapabilityEvent &>(event);
                    // Event snapshots also catch a transient sensitive state
                    // when several capability events are delivered together.
                    sensitive = sensitive || capability.oldFlags().testAny(
                        CapabilityFlag::PasswordOrSensitive) ||
                        capability.newFlags().testAny(CapabilityFlag::PasswordOrSensitive);
                }
                // Privacy/lifecycle transitions must dismiss the whole
                // prediction panel, not just lose its internal marker.
                if (sensitive || type != EventType::InputContextSurroundingTextUpdated) {
                    resetPredict(ic);
                }
                state->updatePersonalizationPrivacy(sensitive);
                if (type == EventType::InputContextSurroundingTextUpdated) {
                    cacheSurroundingText(ic);
                } else {
                    state->clearPersonalizationContext();
                }
            }));
    }

    pyConfig_.shuangpinProfile.annotation().setHidden(true);
    pyConfig_.showShuangpinMode.annotation().setHidden(true);
    pyConfig_.fuzzyConfig->partialSp.annotation().setHidden(true);

    deferredPreload_ = instance_->eventLoop().addDeferEvent([this](
                                                                EventSource *) {
        bool hasCloudPinyin = cloudpinyin() != nullptr;
        for (auto *configPtr : {&config_, &pyConfig_}) {
            configPtr->cloudPinyinEnabled.annotation().setHidden(
                !hasCloudPinyin);
            configPtr->cloudPinyinIndex.annotation().setHidden(!hasCloudPinyin);
            configPtr->cloudPinyinAnimation.annotation().setHidden(
                !hasCloudPinyin);
            configPtr->keepCloudPinyinPlaceHolder.annotation().setHidden(
                !hasCloudPinyin);
            configPtr->cloudpinyin.setHidden(!hasCloudPinyin);
        }
        deferredPreload_.reset();
        return true;
    });
}

PinyinEngine::~PinyinEngine() {}

float PinyinEngine::scoreCandidate(
    const libime::PinyinCandidateFeature &feature, bool useShuangpin,
    const PinyinState *state) const {
    if (!preferences_ || (state && state->personalizationBlocked()) ||
        (useShuangpin && *config_.shuangpinProfile == ShuangpinProfileEnum::Custom &&
         !customShuangpinValid_)) {
        return 0.0F;
    }
    personalization::Query query{feature.input, feature.text, feature.encodedPinyin,
        preferenceScheme(useShuangpin), personalizationInputKind(feature.kind), {}};
    const auto rank = preferences_->rank(query);
    // Diagnostics only; decoder scores and soft-template anchors stay unchanged.
    return static_cast<float>(rank.count);
}

bool PinyinEngine::canUndoLearning(
    InputContext *ic, const libime::PinyinCandidateFeature &f) const {
    const auto *state = ic->propertyFor(&factory_);
    if (state->personalizationBlocked() ||
        ic->capabilityFlags().testAny(CapabilityFlag::PasswordOrSensitive) ||
        !lastLearning_ || state->undoLearning_ != lastLearning_) { return false; }
    const auto scheme = preferenceScheme(state->context_.useShuangpin());
    return std::any_of(state->undoQueries_.begin(), state->undoQueries_.end(),
        [&](const auto &q) {
            return q.input == f.input && q.text == f.text &&
                q.encodedPinyin == f.encodedPinyin && q.scheme == scheme &&
                q.kind == personalizationInputKind(f.kind);
        });
}
void PinyinEngine::undoLearning(
    InputContext *ic, const libime::PinyinCandidateFeature &feature) {
    if (!canUndoLearning(ic, feature)) { return; }
    const auto id = lastLearning_;
    lastLearning_ = 0;
    auto *state = ic->propertyFor(&factory_);
    state->undoLearning_ = 0;
    state->undoQueries_.clear();
    if (preferences_->undo(id)) {
        state->commitEvidence_.reset();
        syncLearnedPhrases(); savePreferences(); updateUI(ic);
    }
}

void PinyinEngine::forgetCandidateSupport(
    const libime::PinyinCandidateFeature &feature, bool useShuangpin) {
    lastLearning_ = 0;
    for (const auto &part : candidateSupportFeatures(feature)) {
        personalization::Query query;
        query.input = part.input;
        query.text = part.text;
        query.encodedPinyin = part.encodedPinyin;
        query.kind = personalizationInputKind(part.kind);
        query.scheme = preferenceScheme(useShuangpin);
        preferences_->forget(query);
    }
    syncLearnedPhrases();
}

bool PinyinEngine::loadCustomShuangpinProfile(std::istream &in) {
    customShuangpinScheme_.clear();
    customShuangpinValid_ = false;
    auto profile = std::make_shared<libime::ShuangpinProfile>(
        in, ime_->correctionProfile().get());
    if (in.bad() || profile->table().empty()) {
        return false;
    }
    customShuangpinScheme_ = profileFingerprint(*profile);
    customShuangpinValid_ = true;
    ime_->setShuangpinProfile(std::move(profile));
    return true;
}

std::string PinyinEngine::preferenceScheme(bool useShuangpin) const {
    if (!useShuangpin) {
        return {};
    }
    if (*config_.shuangpinProfile == ShuangpinProfileEnum::Custom) {
        return customShuangpinValid_ ? customShuangpinScheme_ : "custom-unavailable";
    }
    return shuangpinScheme(config_);
}

void PinyinEngine::cacheSurroundingText(InputContext *inputContext) {
    auto *state = inputContext->propertyFor(&factory_);
    const auto flags = inputContext->capabilityFlags();
    state->updatePersonalizationPrivacy(flags.testAny(CapabilityFlag::PasswordOrSensitive));
    const auto &surrounding = inputContext->surroundingText();
    const auto length = utf8::lengthValidated(surrounding.text());
    if (state->personalizationBlocked() || !flags.test(CapabilityFlag::SurroundingText) ||
        !surrounding.isValid() || surrounding.cursor() != surrounding.anchor() ||
        length == utf8::INVALID_LENGTH || surrounding.cursor() > length) {
        state->clearPersonalizationContext();
        return;
    }
    // A bounded left suffix is hashed immediately and never retained as text.
    const size_t cursor = surrounding.cursor();
    const size_t start = cursor > 32 ? cursor - 32 : 0;
    auto chars = utf8::MakeUTF8CharRange(surrounding.text());
    auto begin = std::next(chars.begin(), start);
    auto end = std::next(chars.begin(), cursor);
    uint64_t hash = UINT64_C(14695981039346656037);
    for (auto it = begin; it != end; ++it) {
        hash = appendContextHash(hash, it.view());
    }
    state->surroundingHash_ = hash;
    const auto window = commitEchoWindow(surrounding.text(), cursor);
    const auto fullHash = window.first;
    const auto boundedCursor = window.second;
    if (state->commitEvidence_) {
        auto &evidence = *state->commitEvidence_;
        if (fullHash == evidence.expectedHash && boundedCursor == evidence.expectedCursor) {
            evidence.confirmed = true;
        } else if (!state->editorHash_ || fullHash != *state->editorHash_ ||
                   boundedCursor != state->editorCursor_ || evidence.confirmed) {
            state->commitEvidence_.reset();
        }
    }
    state->editorHash_ = fullHash;
    state->editorCursor_ = boundedCursor;
}

void PinyinEngine::loadSymbols(const UnixFD &file) {
    if (!file.isValid()) {
        return;
    }
    IFDStreamBuf buffer(file.fd());
    std::istream in(&buffer);
    try {
        PINYIN_DEBUG() << "Loading symbol dict.";
        symbols_.load(in);
    } catch (const std::exception &e) {
        PINYIN_ERROR() << "Failed to load symbol dict: " << e.what();
    }
}

void PinyinEngine::loadDict(const std::string &fullPath,
                            std::list<std::unique_ptr<TaskToken>> &taskTokens) {
    if (fullPath.empty()) {
        return;
    }
    ime_->dict()->addEmptyDict();
    PINYIN_DEBUG() << "Loading pinyin dict " << fullPath;
    std::packaged_task<libime::PinyinDictionary::TrieType()> task([fullPath]() {
        std::ifstream in(fullPath, std::ios::in | std::ios::binary);
        auto trie = libime::PinyinDictionary::load(
            in, libime::PinyinDictFormat::Binary);
        return trie;
    });
    taskTokens.push_back(worker_.addTask(
        std::move(task),
        [this, index = ime_->dict()->dictSize() - 1, fullPath](
            std::shared_future<libime::PinyinDictionary::TrieType> &future) {
            try {
                PINYIN_DEBUG()
                    << "Load pinyin dict " << fullPath << " finished.";
                ime_->dict()->setTrie(index, future.get());
            } catch (const std::exception &e) {
                PINYIN_ERROR() << "Failed to load pinyin dict " << fullPath
                               << ": " << e.what();
            }
        }));
}

void PinyinEngine::loadBuiltInDict() {
    const auto &standardPath = StandardPaths::global();
    {
        auto file =
            standardPath.open(StandardPathsType::PkgData, "pinyin/symbols");
        loadSymbols(file);
    }
    {
        auto file = standardPath.locate(StandardPathsType::PkgData,
                                        "pinyin/chaizi.dict");
        loadDict(file, persistentTask_);
    }
    {
        auto file =
            standardPath.locate(StandardPathsType::Data, "libime/extb.dict");
        // Try again with absolute libime path.
        if (file.empty()) {
            file = standardPath.locate(StandardPathsType::Data,
                                       LIBIME_INSTALL_PKGDATADIR "/extb.dict");
        }
        loadDict(file, persistentTask_);
    }
    if (ime_->dict()->dictSize() !=
        libime::TrieDictionary::UserDict + 1 + NumBuiltInDict) {
        throw std::runtime_error("Failed to load built-in dictionary");
    }
}

void PinyinEngine::loadExtraDict() {
    const auto &standardPath = StandardPaths::global();
    auto files =
        standardPath.locate(StandardPathsType::PkgData, "pinyin/dictionaries",
                            pathfilter::extension(".dict"));
    std::unordered_set<std::filesystem::path> disableFilesSet;
    for (const auto &item :
         standardPath.locate(StandardPathsType::PkgData, "pinyin/dictionaries",
                             pathfilter::extension(".disable")) |
             std::views::transform(
                 [](const auto &item) { return item.first.stem(); })) {
        disableFilesSet.insert(item);
    }
    FCITX_ASSERT(ime_->dict()->dictSize() >=
                 libime::TrieDictionary::UserDict + NumBuiltInDict + 1)
        << "Dict size: " << ime_->dict()->dictSize();
    tasks_.clear();
    ime_->dict()->removeFrom(learnedPhraseDict_ + 1);
    for (auto &file : files) {
        if (disableFilesSet.contains(file.first)) {
            PINYIN_DEBUG() << "Dictionary: " << file.first << " is disabled.";
            continue;
        }
        PINYIN_DEBUG() << "Loading extra dictionary: " << file.first;
        loadDict(file.second, tasks_);
    }
}

void PinyinEngine::loadCustomPhraseTemplates() {
    customPhraseTemplateIdentities_.clear();
    CustomPhraseDict templates;
    for (const auto *name : {"pinyin/optical-module-customphrase",
                             "pinyin/internet-hotwords-customphrase"}) {
        auto file = StandardPaths::global().open(StandardPathsType::PkgData,
                                                 name);
        if (!file.isValid()) {
            continue;
        }
        try {
            IFDStreamBuf buffer(file.fd());
            std::istream in(&buffer);
            templates.load(in, true);
            templates.foreach([this](const std::string &input,
                                     const std::vector<CustomPhrase> &phrases) {
                for (const auto &phrase : phrases) {
                    if (phrase.order() > 0) {
                        customPhraseTemplateIdentities_.insert(
                            customPhraseIdentity(input, phrase.value(), phrase.order()));
                    }
                }
            });
        } catch (const std::exception &e) {
            PINYIN_ERROR() << "Failed to load pinyin phrase template " << name
                           << ": " << e.what();
        }
    }

}

void PinyinEngine::loadCustomPhrase() {
    const auto &standardPath = StandardPaths::global();
    auto file =
        standardPath.open(StandardPathsType::PkgData, "pinyin/customphrase");
    if (!file.isValid()) {
        customPhrase_.clear();
        return;
    }

    try {
        IFDStreamBuf buffer(file.fd());
        std::istream in(&buffer);
        customPhrase_.load(in, true);
    } catch (const std::exception &e) {
        PINYIN_ERROR() << e.what();
    }
}

void PinyinEngine::populateConfig() {
    if (*config_.firstRun) {
        config_.firstRun.setValue(false);
        safeSaveAsIni(config_, "conf/pinyin.conf");
        deferEvent_ = instance_->eventLoop().addDeferEvent([this](
                                                               EventSource *) {
            if (cloudpinyin() && !*config_.cloudPinyinEnabled &&
                notifications()) {
                const auto &key =
                    cloudpinyin()->call<ICloudPinyin::toggleKey>();

                std::string msg;
                if (key.empty()) {
                    msg = _("Do you want to enable cloudpinyin now for better "
                            "prediction? You can always toggle it later in "
                            "configuration.");
                } else {
                    msg = _(
                        "Do you want to enable cloudpinyin now for better "
                        "prediction? You can always toggle it later in "
                        "configuration or by pressing {}.",
                        Key::keyListToString(key, KeyStringFormat::Localized));
                }
                std::vector<std::string> actions = {"yes", _("Yes"), "no",
                                                    _("No")};

                notifications()->call<INotifications::sendNotification>(
                    _("Pinyin"), 0, "fcitx-pinyin", _("Enable Cloudpinyin"),
                    msg, actions, -1,
                    [this](const std::string &action) {
                        if (action == "yes") {
                            for (auto *configPtr : {&config_, &pyConfig_}) {
                                configPtr->cloudPinyinEnabled.setValue(true);
                            }
                            save();
                        }
                    },
                    nullptr);
            }
            deferEvent_.reset();
            return true;
        });
    }
    ime_->setNBest(*config_.nbest);
    ime_->setWordCandidateLimit(*config_.wordCandidateLimit);
    ime_->setPartialLongWordLimit(*config_.longWordLimit);
    ime_->setPreeditMode(*config_.showActualPinyinInPreedit
                             ? libime::PinyinPreeditMode::Pinyin
                             : libime::PinyinPreeditMode::RawText);

    // Setup fuzzy flags.
    libime::PinyinFuzzyFlags flags;
    const auto &fuzzyConfig = *config_.fuzzyConfig;
#define SET_FUZZY_FLAG(VAR, ENUM)                                              \
    if (*fuzzyConfig.VAR) {                                                    \
        flags |= libime::PinyinFuzzyFlag::ENUM;                                \
    }
    SET_FUZZY_FLAG(ue, VE_UE)
    SET_FUZZY_FLAG(commonTypo, CommonTypo)
    SET_FUZZY_FLAG(commonTypo, AdvancedTypo)
    SET_FUZZY_FLAG(lowerCaseMatchLetter, Letter)
    SET_FUZZY_FLAG(inner, Inner)
    SET_FUZZY_FLAG(innerShort, InnerShort)
    SET_FUZZY_FLAG(partialFinal, PartialFinal)
    SET_FUZZY_FLAG(partialSp, PartialSp)
    SET_FUZZY_FLAG(v, V_U)
    SET_FUZZY_FLAG(an, AN_ANG)
    SET_FUZZY_FLAG(en, EN_ENG)
    SET_FUZZY_FLAG(ian, IAN_IANG)
    SET_FUZZY_FLAG(in, IN_ING)
    SET_FUZZY_FLAG(ou, U_OU)
    SET_FUZZY_FLAG(uan, UAN_UANG)
    SET_FUZZY_FLAG(c, C_CH)
    SET_FUZZY_FLAG(f, F_H)
    SET_FUZZY_FLAG(l, L_N)
    SET_FUZZY_FLAG(r, L_R)
    SET_FUZZY_FLAG(s, S_SH)
    SET_FUZZY_FLAG(z, Z_ZH)

    {
        std::shared_ptr<libime::PinyinCorrectionProfile> correctionProfile;
        switch (*fuzzyConfig.correction) {
        case CorrectionLayout::None:
            break;
        case CorrectionLayout::Qwerty:
            correctionProfile =
                std::make_shared<libime::PinyinCorrectionProfile>(
                    libime::BuiltinPinyinCorrectionProfile::Qwerty);
            break;
        }
        ime_->setCorrectionProfile(std::move(correctionProfile));
    }

    if (ime_->correctionProfile()) {
        flags |= libime::PinyinFuzzyFlag::Correction;
    }
    ime_->setFuzzyFlags(flags);

    customShuangpinScheme_.clear();
    customShuangpinValid_ = false;
    if (*config_.shuangpinProfile == ShuangpinProfileEnum::Custom) {
        auto file = StandardPaths::global().open(StandardPathsType::PkgConfig,
                                                 "pinyin/sp.dat");
        if (file.isValid()) {
            try {
                IFDStreamBuf buffer(file.fd());
                std::istream in(&buffer);
                loadCustomShuangpinProfile(in);
            } catch (const std::exception &e) {
                PINYIN_ERROR() << e.what();
            }
        } else {
            PINYIN_ERROR() << "Failed to open shuangpin profile.";
        }
    } else {
        libime::ShuangpinBuiltinProfile profile;
#define TRANS_SP_PROFILE(PROFILE)                                              \
    case ShuangpinProfileEnum::PROFILE:                                        \
        profile = libime::ShuangpinBuiltinProfile::PROFILE;                    \
        break;
        switch (*config_.shuangpinProfile) {
            TRANS_SP_PROFILE(Ziranma)
            TRANS_SP_PROFILE(MS)
            TRANS_SP_PROFILE(Ziguang)
            TRANS_SP_PROFILE(ABC)
            TRANS_SP_PROFILE(Zhongwenzhixing)
            TRANS_SP_PROFILE(PinyinJiajia)
            TRANS_SP_PROFILE(Xiaohe)
            TRANS_SP_PROFILE(GB)
        default:
            profile = libime::ShuangpinBuiltinProfile::Ziranma;
            break;
        }
        ime_->setShuangpinProfile(std::make_shared<libime::ShuangpinProfile>(
            profile, ime_->correctionProfile().get()));
    }

    // Always set a profile to avoid crash.
    if (!ime_->shuangpinProfile()) {
        ime_->setShuangpinProfile(std::make_shared<libime::ShuangpinProfile>(
            libime::ShuangpinBuiltinProfile::Ziranma,
            ime_->correctionProfile().get()));
    }

    quickphraseTriggerRegex_.clear();
    for (const std::string &regStr : *config_.quickphraseTriggerRegex) {
        try {
            std::regex reg{regStr};
            quickphraseTriggerRegex_.push_back(std::move(reg));
        } catch (const std::exception &e) {
            PINYIN_DEBUG() << "Invalid regular expression: \"" << regStr
                           << "\", " << e.what();
        }
    }
    PINYIN_DEBUG() << "Quick Phrase Trigger Regex size: "
                   << quickphraseTriggerRegex_.size();

    ime_->dict()->setFlags(libime::TrieDictionary::UserDict + 1,
                           *config_.chaiziEnabled
                               ? libime::PinyinDictFlag::FullMatch
                               : libime::PinyinDictFlag::Disabled);
    ime_->dict()->setFlags(libime::TrieDictionary::UserDict + 2,
                           *config_.extBEnabled
                               ? libime::PinyinDictFlag::NoFlag
                               : libime::PinyinDictFlag::Disabled);

    pyConfig_ = config_;
}

void PinyinEngine::reloadConfig() {
    PINYIN_DEBUG() << "Reload pinyin config.";
    readAsIni(config_, "conf/pinyin.conf");
    populateConfig();
}
void PinyinEngine::activate(const fcitx::InputMethodEntry &entry,
                            fcitx::InputContextEvent &event) {
    auto *inputContext = event.inputContext();
    // Request addons that gonna be used but not listed in optional
    // dependencies.
    fullwidth();
    chttrans();
    if (*config_.spellEnabled) {
        spell();
    }
    if (pinyinhelper()) {
        // Preload stroke data, since we gonna use it anyway.
        pinyinhelper()->call<IPinyinHelper::loadStroke>();
    }
    for (const auto *actionName : {"chttrans", "punctuation", "fullwidth"}) {
        if (auto *action =
                instance_->userInterfaceManager().lookupAction(actionName)) {
            inputContext->statusArea().addAction(StatusGroup::InputMethod,
                                                 action);
        }
    }
    inputContext->statusArea().addAction(StatusGroup::InputMethod,
                                         &predictionAction_);
    auto *state = inputContext->propertyFor(&factory_);
    state->updatePersonalizationPrivacy(inputContext->capabilityFlags().testAny(
        CapabilityFlag::PasswordOrSensitive));
    state->commitEvidence_.reset();
    state->context_.setUseShuangpin(entry.uniqueName() == "shuangpin");
    state->frozenContextHash_.reset();
    state->contextFrozen_ = false;
    state->context_.clearContextWords();
    if (state->personalizationBlocked()) {
        state->clearPersonalizationContext();
    }
}

void PinyinEngine::deactivate(const fcitx::InputMethodEntry &entry,
                              fcitx::InputContextEvent &event) {
    auto *inputContext = event.inputContext();
    do {
        if (event.type() != EventType::InputContextSwitchInputMethod) {
            break;
        }
        auto *state = inputContext->propertyFor(&factory_);
        if (state->mode_ == PinyinMode::Punctuation) {
            auto candidateList = inputContext->inputPanel().candidateList();
            if (!candidateList) {
                break;
            }
            auto index = candidateList->cursorIndex();
            if (index >= 0) {
                candidateList->candidate(index).select(inputContext);
            }
            break;
        }

        if (state->context_.empty()) {
            break;
        }

        switch (*config_.switchInputMethodBehavior) {
        case SwitchInputMethodBehavior::CommitPreedit:
            inputContext->commitString(preeditCommitString(inputContext));
            break;
        case SwitchInputMethodBehavior::CommitDefault: {
            inputContext->commitString(visibleDefaultCommitText(inputContext));
            break;
        }
        case SwitchInputMethodBehavior::Clear:
            break;
        }
    } while (0);
    reset(entry, event);
}

bool PinyinEngine::handlePuncCandidate(KeyEvent &event) {
    auto *inputContext = event.inputContext();
    auto *state = inputContext->propertyFor(&factory_);
    if (state->mode_ != PinyinMode::Punctuation) {
        return false;
    }
    auto candidateList = inputContext->inputPanel().candidateList();
    if (!candidateList) {
        doReset(inputContext);
        return false;
    }
    if (event.key().check(FcitxKey_BackSpace)) {
        event.filterAndAccept();
        doReset(inputContext);
        return true;
    }
    if (!event.isVirtual()) {
        int idx = event.key().keyListIndex(selectionKeys_);
        if (idx == -1 && *config_.useKeypadAsSelectionKey) {
            idx = event.key().keyListIndex(numpadSelectionKeys_);
        }
        if (idx >= 0) {
            event.filterAndAccept();
            if (idx < candidateList->size()) {
                candidateList->candidate(idx).select(inputContext);
            }
            return true;
        }

        if (auto *movable = candidateList->toCursorMovable()) {
            if (event.key().checkKeyList(*config_.nextCandidate)) {
                movable->nextCandidate();
                updatePuncPreedit(inputContext);
                inputContext->updateUserInterface(
                    UserInterfaceComponent::InputPanel);
                event.filterAndAccept();
                return true;
            }
            if (event.key().checkKeyList(*config_.prevCandidate)) {
                movable->prevCandidate();
                updatePuncPreedit(inputContext);
                inputContext->updateUserInterface(
                    UserInterfaceComponent::InputPanel);
                event.filterAndAccept();
                return true;
            }
        }
    }

    auto index = candidateList->cursorIndex();
    if (index >= 0) {
        candidateList->candidate(index).select(inputContext);
    }

    doReset(inputContext);
    return false;
}

bool PinyinEngine::handleCloudpinyinTrigger(KeyEvent &event) {
    if (cloudpinyin() && event.key().checkKeyList(
                             cloudpinyin()->call<ICloudPinyin::toggleKey>())) {
        config_.cloudPinyinEnabled.setValue(!*config_.cloudPinyinEnabled);
        safeSaveAsIni(config_, "conf/pinyin.conf");

        if (notifications()) {
            notifications()->call<INotifications::showTip>(
                "fcitx-cloudpinyin-toggle", _("Pinyin"), "",
                _("Cloud Pinyin Status"),
                *config_.cloudPinyinEnabled ? _("Cloud Pinyin is enabled.")
                                            : _("Cloud Pinyin is disabled."),
                1000);
        }
        if (*config_.cloudPinyinEnabled) {
            cloudpinyin()->call<ICloudPinyin::resetError>();
        }
        event.filterAndAccept();
        return true;
    }
    return false;
}

bool PinyinEngine::handle2nd3rdSelection(KeyEvent &event) {
    auto *inputContext = event.inputContext();
    auto candidateList = inputContext->inputPanel().candidateList();
    if (!candidateList) {
        return false;
    }

    struct {
        const KeyList &list;
        int selection;
    } keyHandlers[] = {
        // Index starts with 0
        {.list = *config_.secondCandidate, .selection = 1},
        {.list = *config_.thirdCandidate, .selection = 2},
    };

    auto *state = inputContext->propertyFor(&factory_);
    int keyReleased = state->keyReleased_;
    int keyReleasedIndex = state->keyReleasedIndex_;
    // Keep these two values, and reset them in the state
    state->keyReleased_ = -1;
    state->keyReleasedIndex_ = -2;
    const bool isModifier = event.key().isModifier();
    if (event.isRelease()) {
        int idx = 0;
        for (auto &keyHandler : keyHandlers) {
            if (keyReleased == idx &&
                keyReleasedIndex == event.key().keyListIndex(keyHandler.list)) {
                if (isModifier) {
                    if (instance_->globalConfig().checkModifierOnlyKeyTimeout(
                            state->lastKeyPressedTime_) &&
                        keyHandler.selection < candidateList->size()) {
                        candidateList->candidate(keyHandler.selection)
                            .select(inputContext);
                    }
                    state->lastKeyPressedTime_ = 0;
                    event.filterAndAccept();
                    return true;
                }
                event.filter();
                return true;
            }
            idx++;
        }
    }

    if (!event.filtered() && !event.isRelease()) {
        int idx = 0;
        for (auto &keyHandler : keyHandlers) {
            auto keyIdx = event.key().keyListIndex(keyHandler.list);
            if (keyIdx >= 0) {
                state->keyReleased_ = idx;
                state->keyReleasedIndex_ = keyIdx;
                if (isModifier) {
                    state->lastKeyPressedTime_ = now(CLOCK_MONOTONIC);
                    // don't forward to input method, but make it pass
                    // through to client.
                    event.filter();
                    return true;
                }
                if (keyHandler.selection < candidateList->size()) {
                    candidateList->candidate(keyHandler.selection)
                        .select(inputContext);
                }
                event.filterAndAccept();
                return true;
            }
            idx++;
        }
    }
    return false;
}

bool PinyinEngine::handleCandidateList(
    KeyEvent &event, const std::shared_future<uint32_t> &keyChr) {
    auto *inputContext = event.inputContext();
    auto candidateList = inputContext->inputPanel().candidateList();
    if (!candidateList) {
        return false;
    }
    auto *state = inputContext->propertyFor(&factory_);
    if (event.key().checkKeyList(*config_.currentCandidate) &&
        !state->predictWords_) {
        if (!candidateList->empty()) {
            event.filterAndAccept();
            int idx = std::max(candidateList->cursorIndex(), 0);
            PinyinSelectionGuard source(state, state->navigated_
                ? libime::PinyinSelectionSource::DirectSelection
                : libime::PinyinSelectionSource::DefaultAcceptance);
            candidateList->candidate(idx).select(inputContext);
            return true;
        }
    }

    if (event.isVirtual()) {
        return false;
    }

    int idx = event.key().keyListIndex(selectionKeys_);
    if (idx == -1 && *config_.useKeypadAsSelectionKey) {
        idx = event.key().keyListIndex(numpadSelectionKeys_);
    }
    if (idx >= 0) {
        event.filterAndAccept();
        if (idx < candidateList->size()) {
            candidateList->candidate(idx).select(inputContext);
        }
        return true;
    }

    if (event.key().checkKeyList(*config_.prevPage) ||
        event.key().checkKeyList(*config_.nextPage) ||
        event.key().checkKeyList(*config_.prevCandidate) ||
        event.key().checkKeyList(*config_.nextCandidate)) { state->navigated_ = true; }
    if (event.key().checkKeyList(*config_.prevPage)) {
        auto *pageable = candidateList->toPageable();
        if (!pageable->hasPrev()) {
            if (pageable->usedNextBefore()) {
                event.filterAndAccept();
                return true;
            }
            // Only let key go through if it can reach handlePunc.
            auto c = keyChr.get();
            if (event.key().hasModifier() || !c) {
                event.filterAndAccept();
                return true;
            }
        } else {
            event.filterAndAccept();
            pageable->prev();
            inputContext->updateUserInterface(
                UserInterfaceComponent::InputPanel);
            return true;
        }
    }

    if (handleNextPage(event)) {
        return true;
    }

    if (auto *movable = candidateList->toCursorMovable()) {
        if (event.key().checkKeyList(*config_.nextCandidate)) {
            movable->nextCandidate();
            inputContext->updateUserInterface(
                UserInterfaceComponent::InputPanel);
            event.filterAndAccept();
            return true;
        }
        if (event.key().checkKeyList(*config_.prevCandidate)) {
            movable->prevCandidate();
            inputContext->updateUserInterface(
                UserInterfaceComponent::InputPanel);
            event.filterAndAccept();
            return true;
        }
    }
    return false;
}

bool PinyinEngine::handleNextPage(KeyEvent &event) const {
    auto *inputContext = event.inputContext();
    auto candidateList = inputContext->inputPanel().candidateList();
    if (event.key().checkKeyList(*config_.nextPage)) {
        event.filterAndAccept();
        candidateList->toPageable()->next();
        inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
        return true;
    }
    return false;
}

void PinyinEngine::updateFilter(InputContext *inputContext) {
    auto *state = inputContext->propertyFor(&factory_);
    auto &inputPanel = inputContext->inputPanel();

    updatePreedit(inputContext);
    Text aux;
    if (state->mode_ == PinyinMode::StrokeFilter) {
        aux.append(_("[Stroke Filtering]"));
        aux.append(pinyinhelper()->call<IPinyinHelper::prettyStrokeString>(
            state->strokeBuffer_.userInput()));
    }
    inputPanel.setAuxUp(aux);
    inputPanel.setAuxDown(Text());

    auto *candidateList =
        dynamic_cast<CommonCandidateList *>(inputPanel.candidateList().get());
    if (candidateList) {
        auto *pinyinTabbed = dynamic_cast<PinyinTabbedCandidateList *>(
            candidateList->toTabbed());
        if (state->strokeBuffer_.empty() &&
            (!pinyinTabbed || !pinyinTabbed->checked())) {
            candidateList->clearFilter();
        } else {
            candidateList->setFilter([this, pinyinTabbed,
                                      state](const CandidateWord &candidate)
                                         -> bool {
                if (pinyinTabbed && !pinyinTabbed->filter(candidate)) {
                    return false;
                }
                if (!state->strokeBuffer_.empty()) {
                    // For stroke candidate, skip if we are doing stroke filter.
                    if (dynamic_cast<const StrokeCandidateWord *>(&candidate)) {
                        return false;
                    }
                    auto str = candidate.text().toStringForCommit();
                    if (auto length = utf8::lengthValidated(str);
                        length != utf8::INVALID_LENGTH && length >= 1) {
                        auto charRange = utf8::MakeUTF8CharRange(str);
                        for (auto iter = std::begin(charRange),
                                  end = std::end(charRange);
                             iter != end; ++iter) {
                            std::string chr(iter.charRange().first,
                                            iter.charRange().second);
                            auto stroke =
                                pinyinhelper()
                                    ->call<IPinyinHelper::reverseLookupStroke>(
                                        chr);
                            if (stroke.starts_with(
                                    state->strokeBuffer_.userInput())) {
                                return true;
                            }
                        }
                    }
                    return false;
                }
                return true;
            });
        }

        if (candidateList->totalPages() > 0) {
            candidateList->setPage(0);
        }
        if (auto *pinyinList = dynamic_cast<PinyinCandidateList *>(candidateList)) {
            pinyinList->refreshShownDefault();
        }
        if (!candidateList->empty()) { candidateList->setGlobalCursorIndex(0); }
        state->navigated_ = false;
    }
    updatePreedit(inputContext);
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

void PinyinEngine::updateForgetCandidate(InputContext *inputContext) {
    auto *state = inputContext->propertyFor(&factory_);
    auto &inputPanel = inputContext->inputPanel();
    inputPanel.reset();

    updatePreedit(inputContext);
    Text aux(_("[Select the word to remove from history]"));
    inputPanel.setAuxUp(aux);

    auto candidateList = std::make_unique<CommonCandidateList>();
    candidateList->setPageSize(*config_.pageSize);
    candidateList->setCursorPositionAfterPaging(
        CursorPositionAfterPaging::ResetToFirst);

    auto *origCandidateList = state->forgetCandidateList_->toBulk();
    for (int i = 0; i < origCandidateList->totalSize(); i++) {
        const auto &candidate = origCandidateList->candidateFromAll(i);
        if (const auto *pyCandidate =
                dynamic_cast<const PinyinCandidateWord *>(&candidate)) {
            if (static_cast<size_t>(pyCandidate->candidateIndex()) >=
                    state->context_.candidatesToCursor().size() ||
                state->context_
                    .candidateFullPinyin(state->context_.candidatesToCursor()
                                             [pyCandidate->candidateIndex()])
                    .empty()) {
                continue;
            }

            candidateList->append<ForgetCandidateWord>(
                this, pyCandidate->text(), pyCandidate->candidateIndex());
        }
    }
    candidateList->setSelectionKey(selectionKeys_);
    if (!candidateList->empty()) {
        candidateList->setGlobalCursorIndex(0);
    }
    inputContext->inputPanel().setCandidateList(std::move(candidateList));
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

void PinyinEngine::resetStroke(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&factory_);
    state->strokeBuffer_.clear();
    if (state->mode_ == PinyinMode::StrokeFilter) {
        state->mode_ = PinyinMode::Normal;
    }
}

void PinyinEngine::resetForgetCandidate(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&factory_);
    state->forgetCandidateList_.reset();
    if (state->mode_ == PinyinMode::ForgetCandidate) {
        state->mode_ = PinyinMode::Normal;
    }
}

void PinyinEngine::forgetCandidate(InputContext *inputContext, size_t index) {
    auto *state = inputContext->propertyFor(&factory_);

    const std::string currentInput = state->context_.userInput();
    const bool compositionSensitive = state->compositionSensitive_;

    if (index < state->context_.candidatesToCursor().size()) {
        const auto sentence = state->context_.candidatesToCursor()[index];
        const auto py = state->context_.candidateFullPinyin(index);
        std::vector<std::string> words;
        for (const auto *word : sentence.sentence()) { words.push_back(word->word()); }
        const auto text = sentence.toString();
        if (!inputContext->capabilityFlags().testAny(
                CapabilityFlag::PasswordOrSensitive)) {
            const auto feature = state->context_.candidateFeatureToCursor(index);
            forgetCandidateSupport(feature, state->context_.useShuangpin());
            savePreferences();
        }
        // If this is a word, remove it from user dict.
        if (sentence.size() == 1) {
            state->context_.ime()->dict()->removeWord(
                libime::PinyinDictionary::UserDict, py, text);
        }
        for (const auto &word : words) {
            state->context_.ime()->model()->history().forget(word);
        }
    }
    resetForgetCandidate(inputContext);
    doReset(inputContext);

    state->compositionSensitive_ = compositionSensitive;
    state->context_.type(currentInput);
    updateUI(inputContext);
}

void PinyinEngine::saveCustomPhrase() {
    instance_->eventDispatcher().scheduleWithContext(watch(), [this]() {
        StandardPaths::global().safeSave(
            StandardPathsType::PkgData, "pinyin/customphrase", [this](int fd) {
                OFDStreamBuf buffer(fd);
                std::ostream out(&buffer);
                try {
                    customPhrase_.save(out);
                    return static_cast<bool>(out);
                } catch (const std::exception &e) {
                    PINYIN_ERROR()
                        << "Failed to save custom phrase: " << e.what();
                    return false;
                }
            });
    });
}

void PinyinEngine::savePreferences() {
    if (!preferences_ || !preferences_->dirty()) {
        return;
    }
    instance_->eventDispatcher().scheduleWithContext(watch(), [this]() {
        savePreferencesNow();
    });
}

bool PinyinEngine::writeLearningState(std::ostream &out) const {
    // Read-only snapshots let integration tests distinguish sidecar learning
    // from the decoder's dictionary/history without touching real user files.
    ime_->dict()->save(libime::PinyinDictionary::UserDict, out,
                       libime::PinyinDictFormat::Text);
    out << '\n';
    ime_->model()->history().dump(out);
    return static_cast<bool>(out);
}

float PinyinEngine::candidatePreferenceScore(
    InputContext *inputContext, const std::string &text) const {
    const auto *state = inputContext->propertyFor(&factory_);
    const auto list = inputContext->inputPanel().candidateList();
    if (list && list->toBulk()) {
        for (int i = 0; i < list->toBulk()->totalSize(); ++i) {
            const auto &candidate = list->toBulk()->candidateFromAll(i);
            const auto *py = dynamic_cast<const PinyinAbstractCandidateWord *>(&candidate);
            if (py && py->candidateFeature() && candidate.text().toString() == text) {
                return scoreCandidate(*py->candidateFeature(),
                                      state->context_.useShuangpin(), state);
            }
        }
    }
    return 0.0F;
}

bool PinyinEngine::writePreferences(std::ostream &out) const {
    if (!preferences_ || !preferences_->save(out)) {
        return false;
    }
    try {
        out.flush();
        return static_cast<bool>(out);
    } catch (const std::ios_base::failure &) {
        return false;
    }
}

bool PinyinEngine::savePreferencesNow() {
    if (!preferences_ || !preferences_->dirty()) {
        return true;
    }
    if (preferencesWriteProtected_) { return false; }
    if (preferences_->needsLegacyBackup()) {
        if (legacyPreferences_.empty() ||
            !StandardPaths::global().safeSave(StandardPathsType::PkgData,
                "pinyin/user.preferences.v" + std::to_string(preferences_->loadedVersion()) + ".bak", [this](int fd) {
                    try {
                        OFDStreamBuf buffer(fd);
                        std::ostream out(&buffer);
                        out.write(legacyPreferences_.data(),
                                  static_cast<std::streamsize>(legacyPreferences_.size()));
                        out.flush();
                        return static_cast<bool>(out);
                    } catch (const std::ios_base::failure &) {
                        return false;
                    }
                })) {
            PINYIN_ERROR() << "Failed to back up legacy pinyin preferences.";
            return false;
        }
    }
    const bool saved = StandardPaths::global().safeSave(
        StandardPathsType::PkgData, "pinyin/user.preferences", [this](int fd) {
            OFDStreamBuf buffer(fd);
            std::ostream out(&buffer);
            return writePreferences(out);
        });
    if (saved) {
        preferences_->markSaved();
        legacyPreferences_.clear();
    } else {
        PINYIN_ERROR() << "Failed to save pinyin preferences.";
    }
    return saved;
}

void PinyinEngine::pinCustomPhrase(InputContext *inputContext,
                                   const std::string &customPhrase) {
    auto *state = inputContext->propertyFor(&factory_);
    state->updatePersonalizationPrivacy(inputContext->capabilityFlags().testAny(
        CapabilityFlag::PasswordOrSensitive));
    if (state->personalizationBlocked()) {
        return;
    }
    auto &context = state->context_;
    // Precompute some values.
    const auto selectedLength = context.selectedLength();
    const auto pyLength = context.cursor() > selectedLength
                              ? context.cursor() - selectedLength
                              : std::string::npos;
    const auto py = context.userInput().substr(selectedLength, pyLength);
    customPhrase_.pinPhrase(py, customPhrase);
    preferences_->setManualPin(py, customPhrase, true);

    resetStroke(inputContext);
    updateUI(inputContext);
    saveCustomPhrase();
    savePreferences();
}

void PinyinEngine::deleteCustomPhrase(
    InputContext *inputContext, const std::string &customPhrase,
    const std::optional<libime::PinyinCandidateFeature> &feature) {
    if (inputContext->capabilityFlags().testAny(
            CapabilityFlag::PasswordOrSensitive)) {
        return;
    }
    auto *state = inputContext->propertyFor(&factory_);
    auto &context = state->context_;
    // Precompute some values.
    const auto selectedLength = context.selectedLength();
    const auto pyLength = context.cursor() > selectedLength
                              ? context.cursor() - selectedLength
                              : std::string::npos;
    const auto py = context.userInput().substr(selectedLength, pyLength);
    customPhrase_.removePhrase(py, customPhrase);
    preferences_->setManualPin(py, customPhrase, false);
    if (feature) {
        forgetCandidateSupport(*feature, context.useShuangpin());
    }

    resetStroke(inputContext);
    updateUI(inputContext);
    saveCustomPhrase();
    savePreferences();
}

bool PinyinEngine::handleStrokeFilter(
    KeyEvent &event, const std::shared_future<uint32_t> &keyChr) {
    auto *inputContext = event.inputContext();
    auto candidateList = inputContext->inputPanel().candidateList();
    auto *state = inputContext->propertyFor(&factory_);
    if (state->mode_ == PinyinMode::Normal) {
        if (candidateList && !candidateList->empty() &&
            candidateList->toBulk() &&
            event.key().checkKeyList(*config_.selectByStroke) &&
            pinyinhelper()) {
            resetStroke(inputContext);
            state->mode_ = PinyinMode::StrokeFilter;
            updateFilter(inputContext);
            handleNextPage(event);

            event.filterAndAccept();
            return true;
        }
        return false;
    }

    if (state->mode_ != PinyinMode::StrokeFilter) {
        return false;
    }

    event.filterAndAccept();
    // A special case that allow prev page to quit stroke filtering.
    if ((state->strokeBuffer_.empty() &&
         event.key().checkKeyList(*config_.prevPage))) {
        auto candidateList = inputContext->inputPanel().candidateList();
        if (candidateList && candidateList->toPageable() &&
            candidateList->toPageable()->currentPage() <= 1) {
            resetStroke(inputContext);
            updateUI(inputContext);
            return true;
        }
    }

    if (handleCandidateList(event, keyChr)) {
        return true;
    }
    // Skip all key combination.
    if (event.key().states().testAny(KeyState::SimpleMask)) {
        return true;
    }

    if (event.key().check(FcitxKey_Escape)) {
        resetStroke(inputContext);
        updateUI(inputContext);
        return true;
    }
    if (event.key().check(FcitxKey_BackSpace)) {
        // Do backspace is stroke is not empty.
        if (!state->strokeBuffer_.empty()) {
            state->strokeBuffer_.backspace();
            updateFilter(inputContext);
        } else {
            // Exit stroke mode when stroke buffer is empty.
            resetStroke(inputContext);
            updateUI(inputContext);
        }
        return true;
    }
    // if it gonna commit something
    auto c = keyChr.get();
    if (!c) {
        return true;
    }

    if (event.key().check(FcitxKey_h) || event.key().check(FcitxKey_p) ||
        event.key().check(FcitxKey_s) || event.key().check(FcitxKey_n) ||
        event.key().check(FcitxKey_z)) {
        static const std::unordered_map<FcitxKeySym, char> strokeMap{
            {FcitxKey_h, '1'},
            {FcitxKey_s, '2'},
            {FcitxKey_p, '3'},
            {FcitxKey_n, '4'},
            {FcitxKey_z, '5'}};
        if (auto iter = strokeMap.find(event.key().sym());
            iter != strokeMap.end()) {
            state->strokeBuffer_.type(iter->second);
            updateFilter(inputContext);
        }
    }

    return true;
}

bool PinyinEngine::handleForgetCandidate(KeyEvent &event) {
    auto *inputContext = event.inputContext();
    auto candidateList = inputContext->inputPanel().candidateList();
    auto *state = inputContext->propertyFor(&factory_);
    if (state->mode_ == PinyinMode::Normal) {
        if (!state->predictWords_ && candidateList && !candidateList->empty() &&
            candidateList->toBulk() &&
            event.key().checkKeyList(*config_.forgetWord)) {
            resetForgetCandidate(inputContext);
            state->forgetCandidateList_ = std::move(candidateList);
            state->mode_ = PinyinMode::ForgetCandidate;
            updateForgetCandidate(inputContext);
            event.filterAndAccept();
            return true;
        }
        return false;
    }

    if (state->mode_ != PinyinMode::ForgetCandidate) {
        return false;
    }

    event.filterAndAccept();
    // Skip all key combination.
    if (event.key().states().testAny(KeyState::SimpleMask)) {
        return true;
    }

    if (event.key().check(FcitxKey_Escape)) {
        resetForgetCandidate(inputContext);
        updateUI(inputContext);
        return true;
    }
    return true;
}

bool PinyinEngine::handlePunc(KeyEvent &event,
                              const std::shared_future<uint32_t> &keyChr) {
    auto *inputContext = event.inputContext();
    auto candidateList = inputContext->inputPanel().candidateList();
    auto *state = inputContext->propertyFor(&factory_);
    if (event.filtered()) {
        return false;
    }
    // if it gonna commit something
    auto c = keyChr.get();
    if (event.key().hasModifier() || !c) {
        // Handle quick phrase with modifier
        if (event.key().check(*config_.quickphraseKey) && quickphrase()) {
            quickphrase()->call<IQuickPhrase::trigger>(inputContext, "", "", "",
                                                       "", Key());
            event.filterAndAccept();
            return true;
        }
        return false;
    }
    state->commitEvidence_.reset();
    PinyinSelectionGuard source(state, libime::PinyinSelectionSource::Automatic);
    if (candidateList && !candidateList->empty()) {
        int idx = std::max(candidateList->cursorIndex(), 0);
        candidateList->candidate(idx).select(inputContext);
    }

    // We can't emit punctuation right now, since it's not yet fully selected.
    // There is an option to split the current input, however, it may not be
    // sane to do so based on the partial input and cursor location. E.g.
    // current input is n|i hao, and you press ",". Candidate will be filtered
    // until "ni", instead of "n". which means you are not inserting "," between
    // n & i. Thus, let's just make it select the default candidate.
    // Also, it can not work with punctuation candidate, or type punc in pair.
    if (!state->context_.empty()) {
        event.filterAndAccept();
        return true;
    }
    // It's a key not handled by engine, just clear the word context.
    // Need to do after candidate selection, so the context is properly reset.
    state->context_.clearContextWords();

    std::string punc;
    std::string puncAfter;
    // skip key pad
    if (c && !event.key().isKeyPad()) {
        auto candidates =
            punctuation()->call<IPunctuation::getPunctuationCandidates>("zh_CN",
                                                                        c);
        auto pushResult = punctuation()->call<IPunctuation::pushPunctuationV2>(
            "zh_CN", inputContext, c);
        if (candidates.size() == 1) {
            std::tie(punc, puncAfter) = pushResult;
        } else if (candidates.size() > 1) {
            updatePuncCandidate(inputContext, utf8::UCS4ToUTF8(c), candidates);
            event.filterAndAccept();
            return true;
        }
    }
    if (!event.isVirtual() && event.key().check(*config_.quickphraseKey) &&
        quickphrase()) {
        auto keyString = utf8::UCS4ToUTF8(c);
        // s is punc or key
        auto output = !punc.empty() ? (punc + puncAfter) : keyString;
        // alt is key or empty
        auto altOutput = !punc.empty() ? keyString : "";
        // if no punc: key -> key (s = key, alt = empty)
        // if there's punc: key -> punc, return -> key (s = punc, alt =
        // key)
        std::string text;
        if (!output.empty()) {
            if (!altOutput.empty()) {
                text = _("Press {} for {} and Return for {}", keyString, output,
                         altOutput);
            } else {
                text = _("Press {} for {}", keyString, output);
            }
        }
        quickphrase()->call<IQuickPhrase::trigger>(
            inputContext, text, "", output, altOutput, *config_.quickphraseKey);
        event.filterAndAccept();
        return true;
    }
    if (!punc.empty()) {
        event.filterAndAccept();
        auto paired = punc + puncAfter;
        if (inputContext->capabilityFlags().test(
                CapabilityFlag::CommitStringWithCursor)) {
            if (size_t length = utf8::lengthValidated(punc);
                length != 0 && length != utf8::INVALID_LENGTH) {
                inputContext->commitStringWithCursor(paired, length);
            } else {
                inputContext->commitString(paired);
            }
        } else {
            inputContext->commitString(paired);
            if (size_t length = utf8::lengthValidated(puncAfter);
                length != 0 && length != utf8::INVALID_LENGTH) {
                for (size_t i = 0; i < length; i++) {
                    inputContext->forwardKey(Key(FcitxKey_Left));
                }
            }
        }
    }
    state->lastIsPunc_ = true;
    return false;
}

bool PinyinEngine::handleCompose(KeyEvent &event) {
    auto *inputContext = event.inputContext();
    auto *state = inputContext->propertyFor(&factory_);
    if (event.key().states().testAny(
            KeyStates{KeyState::Ctrl, KeyState::Super}) ||
        state->mode_ != PinyinMode::Normal) {
        return false;
    }
    auto candidateList = inputContext->inputPanel().candidateList();
    if (event.filtered()) {
        return false;
    }
    auto compose =
        instance_->processComposeString(inputContext, event.key().sym());
    if (!compose) {
        // invalid compose or in the middle of compose.
        event.filterAndAccept();
        return true;
    }
    // Handle the key just like punc select.
    if (!compose->empty()) {
        state->commitEvidence_.reset();
        PinyinSelectionGuard source(state, libime::PinyinSelectionSource::Automatic);
        // Reset predict in case we are in predict.
        resetPredict(inputContext);
        // punc like auto selection.
        auto candidateList = inputContext->inputPanel().candidateList();
        if (candidateList && !candidateList->empty()) {
            candidateList->candidate(0).select(inputContext);
        }
        inputContext->commitString(*compose);
        event.filterAndAccept();
        return true;
    }
    return false;
}

void PinyinEngine::resetPredict(InputContext *inputContext) {
    auto *state = inputContext->propertyFor(&factory_);
    if (!state->predictWords_) {
        return;
    }
    state->predictWords_.reset();
    inputContext->inputPanel().reset();
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

void PinyinEngine::keyEvent(const InputMethodEntry &entry, KeyEvent &event) {
    FCITX_UNUSED(entry);
    auto *inputContext = event.inputContext();
    auto *state = inputContext->propertyFor(&factory_);
    state->updatePersonalizationPrivacy(inputContext->capabilityFlags().testAny(
        CapabilityFlag::PasswordOrSensitive));
    if (!state->personalizationBlocked()) {
        PINYIN_DEBUG() << "Pinyin receive key: " << event.key() << " "
                       << event.isRelease();
    }

    std::shared_future<uint32_t> keyChr =
        std::async(std::launch::deferred, [sym = event.key().sym()] {
            return Key::keySymToUnicode(sym);
        }).share();
    std::shared_future<std::string> keyStr =
        std::async(std::launch::deferred, [&keyChr] {
            return utf8::UCS4ToUTF8(keyChr.get());
        }).share();

    // 2nd/3rd selection is allowed to be modifier only, handle them before we
    // skip the release.
    if (handle2nd3rdSelection(event)) {
        return;
    }

    // by pass all key release
    if (event.isRelease()) {
        return;
    }
    if (event.key().check(FcitxKey_BackSpace) || event.key().check(FcitxKey_Delete) ||
        event.key().check(FcitxKey_Left) || event.key().check(FcitxKey_Right) ||
        event.key().check(FcitxKey_Home) || event.key().check(FcitxKey_End) ||
        event.key().checkKeyList(*config_.commitRawInput)) {
        state->commitEvidence_.reset();
    }

    // Small hack to debug tabbed candidate on desktop.
#if 0
    KeyList list;
    list.push_back(Key(FcitxKey_1, KeyState::Alt));
    list.push_back(Key(FcitxKey_2, KeyState::Alt));
    list.push_back(Key(FcitxKey_3, KeyState::Alt));
    list.push_back(Key(FcitxKey_4, KeyState::Alt));
    list.push_back(Key(FcitxKey_5, KeyState::Alt));
    list.push_back(Key(FcitxKey_6, KeyState::Alt));
    if (auto candidateList = inputContext->inputPanel().candidateList()) {
        if (auto *tabbed = candidateList->toTabbed()) {
            auto actions = tabbed->tabActions();
            if (auto idx = event.key().keyListIndex(list); idx >= 0 && idx < actions.size()) {
                tabbed->triggerTabAction(actions[idx].id());
                event.filterAndAccept();
                return;
            }
        }
    }
#endif

    if (handlePuncCandidate(event)) {
        return;
    }

    // and by pass all modifier
    if (event.key().isModifier()) {
        return;
    }

    if (handleCloudpinyinTrigger(event)) {
        return;
    }

    auto candidateList = inputContext->inputPanel().candidateList();
    bool lastIsPunc = state->lastIsPunc_;
    state->lastIsPunc_ = false;

    if (handleStrokeFilter(event, keyChr)) {
        return;
    }

    if (handleCompose(event)) {
        return;
    }

    // handle number key selection and prev/next page/candidate.
    if (handleCandidateList(event, keyChr)) {
        return;
    }

    if (handleForgetCandidate(event)) {
        return;
    }

    // In prediction, as long as it's not candidate selection, clear, then
    // fallback
    // to remaining operation.
    if (state->predictWords_) {
        resetPredict(inputContext);
        if (event.key().check(FcitxKey_Escape) ||
            (event.key().check(FcitxKey_BackSpace) &&
             (*config_.backspaceBehaviorOnPrediction ==
                  BackspaceBehaviorOnPrediction::OnlyClearCandidates ||
              (*config_.backspaceBehaviorOnPrediction ==
                   BackspaceBehaviorOnPrediction::
                       BackspaceWhenNotUsingOnScreenKeyboard &&
               event.isVirtual()))) ||
            event.key().check(FcitxKey_Delete)) {
            event.filterAndAccept();
            return;
        }
    }

    auto checkSp = [this, &keyChr](const KeyEvent &event, PinyinState *state) {
        auto shuangpinProfile = ime_->shuangpinProfile();
        if (!state->context_.useShuangpin() || !shuangpinProfile ||
            !event.key().isSimple()) {
            return false;
        }
        // event.key().isSimple() make sure the return value is within range of
        // char.
        char chr = keyChr.get();
        return (!state->context_.empty() &&
                shuangpinProfile->validInput().contains(chr)) ||
               (state->context_.empty() &&
                shuangpinProfile->validInitial().contains(chr));
    };

    if (!event.key().hasModifier() && quickphrase() &&
        !quickphraseTriggerRegex_.empty() && !keyStr.get().empty() &&
        state->context_.selectedLength() == 0 &&
        state->context_.cursor() == state->context_.size()) {
        std::string text =
            stringutils::concat(state->context_.userInput(), keyStr.get());
        for (const auto &reg : quickphraseTriggerRegex_) {
            if (std::regex_search(text, reg,
                                  std::regex_constants::match_default)) {
                // Keep the current state before reset.
                const std::string origin = state->context_.userInput();
                const bool compositionSensitive = state->compositionSensitive_;
                doReset(inputContext);
                quickphrase()->call<IQuickPhrase::trigger>(inputContext, "", "",
                                                           "", "", Key());
                quickphrase()->call<IQuickPhrase::setBufferWithRestoreCallback>(
                    inputContext, text, origin,
                    [this, compositionSensitive](InputContext *ic, const std::string &origin) {
                        if (this->instance()->inputMethodEngine(ic) == this) {
                            auto *state = ic->propertyFor(&factory_);
                            doReset(ic);
                            state->compositionSensitive_ = compositionSensitive;
                            state->context_.type(origin);
                            updateUI(ic);
                        }
                    });
                event.filterAndAccept();
                return;
            }
        }
    }

    if (event.key().isLAZ() || event.key().isUAZ() ||
        (event.key().check(FcitxKey_apostrophe) && !state->context_.empty()) ||
        checkSp(event, state)) {
        // first v, use it to trigger quickphrase
        if (*config_.useVAsQuickphrase && quickphrase() &&
            state->context_.empty()) {
            const bool isSp = state->context_.useShuangpin();
            if ((event.key().check(FcitxKey_v) && !isSp) ||
                (event.key().check(FcitxKey_V) && isSp)) {
                const std::string leadingString =
                    Key::keySymToUTF8(event.key().sym());

                quickphrase()->call<IQuickPhrase::trigger>(
                    inputContext, "", leadingString, "", "",
                    Key(FcitxKey_None));
                event.filterAndAccept();
                return;
            }
        }
        event.filterAndAccept();
        if (state->context_.empty() || !state->contextFrozen_) {
            state->customLearning_.clear();
            state->freezePersonalizationContext();
        }
        if (!state->context_.type(keyStr.get())) {
            return;
        }
    } else if (!state->context_.empty()) {
        // key to handle when it is not empty.
        if (event.key().check(FcitxKey_BackSpace)) {
            auto &context = state->context_;
            if (event.isVirtual()) {
                // Delete pending input before undoing a selected prefix. At
                // the start there is no character to the left: remove the
                // adjacent pending character instead of accepting a no-op.
                if (context.selectedLength() &&
                    context.cursor() == context.selectedLength()) {
                    context.cancel();
                } else if (!context.backspace()) {
                    context.del();
                }
            } else if (*config_.useBackSpaceToUnselect &&
                       context.selectedLength()) {
                context.cancel();
            } else {
                context.backspace();
            }
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Delete) ||
                   event.key().check(FcitxKey_KP_Delete)) {
            state->context_.del();
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_BackSpace, KeyState::Ctrl)) {
            if (state->context_.cursor() == state->context_.selectedLength()) {
                state->context_.cancel();
            }
            auto cursor = state->context_.pinyinBeforeCursor();
            if (cursor >= 0) {
                state->context_.erase(cursor, state->context_.cursor());
            }
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Delete, KeyState::Ctrl) ||
                   event.key().check(FcitxKey_KP_Delete, KeyState::Ctrl)) {
            auto cursor = state->context_.pinyinAfterCursor();
            if (cursor >= 0 &&
                static_cast<size_t>(cursor) <= state->context_.size()) {
                state->context_.erase(state->context_.cursor(), cursor);
            }
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Home) ||
                   event.key().check(FcitxKey_KP_Home)) {
            state->context_.setCursor(state->context_.selectedLength());
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_End) ||
                   event.key().check(FcitxKey_KP_End)) {
            state->context_.setCursor(state->context_.size());
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Left) ||
                   event.key().check(FcitxKey_KP_Left)) {
            if (state->context_.cursor() == state->context_.selectedLength()) {
                state->context_.cancel();
            }
            auto cursor = state->context_.cursor();
            if (cursor > 0) {
                state->context_.setCursor(cursor - 1);
            }
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Right) ||
                   event.key().check(FcitxKey_KP_Right)) {
            auto cursor = state->context_.cursor();
            if (cursor < state->context_.size()) {
                state->context_.setCursor(cursor + 1);
            }
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Left, KeyState::Ctrl) ||
                   event.key().check(FcitxKey_KP_Left, KeyState::Ctrl)) {
            if (state->context_.cursor() == state->context_.selectedLength()) {
                state->context_.cancel();
            }
            auto cursor = state->context_.pinyinBeforeCursor();
            if (cursor >= 0) {
                state->context_.setCursor(cursor);
            }
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Right, KeyState::Ctrl) ||
                   event.key().check(FcitxKey_KP_Right, KeyState::Ctrl)) {
            auto cursor = state->context_.pinyinAfterCursor();
            if (cursor >= 0 &&
                static_cast<size_t>(cursor) <= state->context_.size()) {
                state->context_.setCursor(cursor);
            }
            event.filterAndAccept();
        } else if (event.key().check(FcitxKey_Escape)) {
            state->context_.clear();
            event.filterAndAccept();
        } else if (event.key().checkKeyList(*config_.commitRawInput)) {
            inputContext->commitString(preeditCommitString(inputContext));
            state->context_.clear();
            state->context_.clearContextWords();
            event.filterAndAccept();
        } else if (auto maybeIdx =
                       selectCharFromCandidateIndex(event.key(), config_)) {
            do {
                if (!candidateList || candidateList->empty() ||
                    candidateList->cursorIndex() < 0) {
                    break;
                }
                auto idx = maybeIdx.value();
                const auto &candidate =
                    candidateList->candidate(candidateList->cursorIndex());
                auto str = candidate.text().toStringForCommit();
                // Validate string and length.
                auto len = utf8::lengthValidated(str);
                if (len == utf8::INVALID_LENGTH || len == 0) {
                    break;
                }
                if (idx < 0) {
                    idx = len - 1;
                }
                if (static_cast<size_t>(idx) >= len) {
                    break;
                }
                // Get idx-th char.
                const std::string_view chr =
                    std::next(utf8::MakeUTF8CharRange(str).begin(), idx).view();
                auto segmentLength =
                    state->context_.size() - state->context_.selectedLength();
                const auto *pyCandidate =
                    dynamic_cast<const PinyinCandidateWord *>(&candidate);
                if (pyCandidate) {
                    const auto &contextCandidates =
                        state->context_.candidatesToCursor();
                    if (static_cast<size_t>(pyCandidate->candidateIndex()) <
                        contextCandidates.size()) {
                        const auto &sentence =
                            contextCandidates[pyCandidate->candidateIndex()]
                                .sentence();
                        const auto candidateSegmentLength =
                            sentence.back()->to()->index();
                        segmentLength =
                            std::min(segmentLength, candidateSegmentLength);
                    }
                }
                if (const auto *abstractCandidate =
                        dynamic_cast<const PinyinAbstractCandidateWord *>(
                            &candidate);
                    abstractCandidate && abstractCandidate->candidateFeature() &&
                    abstractCandidate->shownDefault()) {
                    state->context_.selectCustom(
                        segmentLength, chr, "",
                        abstractCandidate->selectionIntent(),
                        *abstractCandidate->shownDefault());
                } else {
                    state->context_.selectCustom(segmentLength, chr);
                }
                event.filterAndAccept();
            } while (false);
        }
    } else if (event.key().check(FcitxKey_BackSpace)) {
        if (lastIsPunc) {
            const std::string &puncStr =
                punctuation()->call<IPunctuation::cancelLast>("zh_CN",
                                                              inputContext);
            if (!puncStr.empty()) {
                // forward the original key is the best choice.
                state->cancelLastEvent_ = instance()->eventLoop().addTimeEvent(
                    CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + 3000, 1,
                    [this, ref = inputContext->watch(),
                     puncStr = puncStr](EventSourceTime *, uint64_t) {
                        if (auto *inputContext = ref.get()) {
                            inputContext->commitString(puncStr);
                            auto *state = inputContext->propertyFor(&factory_);
                            state->cancelLastEvent_.reset();
                        }
                        return true;
                    });
                event.filter();
                return;
            }
        }
    }
    if (handlePunc(event, keyChr)) {
        return;
    }

    if (event.filtered() && event.accepted()) {
        updateUI(inputContext);
    }
}

void PinyinEngine::setSubConfig(const std::string &path,
                                const RawConfig &config) {
    FCITX_UNUSED(config);
    if (path == "clearuserdict" || path == "clearalldict") {
        lastLearning_ = 0;
        instance_->inputContextManager().foreach([this](InputContext *ic) {
            auto *state = ic->propertyFor(&factory_);
            state->clearPersonalizationContext();
            // Keep the draft, but do not relearn selections made before clearing.
            state->compositionSensitive_ = !state->context_.empty();
            state->predictWords_.reset();
            return true;
        });
        ime_->dict()->clear(libime::PinyinDictionary::UserDict);
        if (path == "clearuserdict") { preferences_->clearPhrases(); }
        else {
            preferences_->clearLearned();
            ime_->model()->history().clear();
        }
        syncLearnedPhrases();
        savePreferences();
        instance_->inputContextManager().foreach([this](InputContext *ic) {
            auto *state = ic->propertyFor(&factory_);
            if (!state->context_.empty()) { updateUI(ic); }
            return true;
        });
        return;
    }
    if (path == "dictmanager") {
        loadExtraDict();
    } else if (path == "customphrase") {
        loadCustomPhrase();
    }
}

void PinyinEngine::reset(const InputMethodEntry & /*entry*/,
                         InputContextEvent &event) {
    auto *inputContext = event.inputContext();
    doReset(inputContext);
}

void PinyinEngine::doReset(InputContext *inputContext) const {
    auto *state = inputContext->propertyFor(&factory_);
    resetStroke(inputContext);
    resetForgetCandidate(inputContext);
    state->mode_ = PinyinMode::Normal;
    state->context_.clear();
    state->predictWords_.reset();
    state->clearPersonalizationContext();
    inputContext->inputPanel().reset();
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
    // state->lastIsPunc_ = false;

    state->keyReleased_ = -1;
    state->keyReleasedIndex_ = -2;
    instance_->resetCompose(inputContext);
}

void PinyinEngine::save() {
    safeSaveAsIni(config_, "conf/pinyin.conf");
    const auto &standardPath = StandardPaths::global();
    standardPath.safeSave(
        StandardPathsType::PkgData, "pinyin/user.dict", [this](int fd) {
            OFDStreamBuf buffer(fd);
            std::ostream out(&buffer);
            try {
                ime_->dict()->save(libime::PinyinDictionary::UserDict, out,
                                   libime::PinyinDictFormat::Binary);
                return static_cast<bool>(out);
            } catch (const std::exception &e) {
                PINYIN_ERROR() << "Failed to save pinyin dict: " << e.what();
                return false;
            }
        });
    standardPath.safeSave(
        StandardPathsType::PkgData, "pinyin/user.history", [this](int fd) {
            OFDStreamBuf buffer(fd);
            std::ostream out(&buffer);
            try {
                ime_->model()->save(out);
                return true;
            } catch (const std::exception &e) {
                PINYIN_ERROR() << "Failed to save pinyin history: " << e.what();
                return false;
            }
        });
    savePreferencesNow();
}

std::string PinyinEngine::subMode(const InputMethodEntry &entry,
                                  InputContext &inputContext) {
    FCITX_UNUSED(inputContext);
    if (entry.uniqueName() == "shuangpin" && *config_.showShuangpinMode &&
        *config_.shuangpinProfile != ShuangpinProfileEnum::Custom) {
        return ShuangpinProfileEnumI18NAnnotation::toString(
            *config_.shuangpinProfile);
    }
    return {};
}

const Configuration *PinyinEngine::getConfig() const { return &config_; }

const Configuration *
PinyinEngine::getConfigForInputMethod(const InputMethodEntry &entry) const {
    // Hide shuangpin options.
    if (entry.uniqueName() == "pinyin") {
        return &pyConfig_;
    }
    return &config_;
}

void PinyinEngine::invokeActionImpl(const InputMethodEntry &entry,
                                    InvokeActionEvent &event) {
    auto *inputContext = event.inputContext();
    auto *state = inputContext->propertyFor(&factory_);
    auto &context = state->context_;
    auto &inputPanel = inputContext->inputPanel();
    if (event.cursor() < 0 ||
        event.action() != InvokeActionEvent::Action::LeftClick ||
        !inputContext->capabilityFlags().test(CapabilityFlag::Preedit)) {
        InputMethodEngineV3::invokeActionImpl(entry, event);
        return;
    }
    auto [clientPreedit, _] = this->preedit(inputContext);

    auto preedit = clientPreedit.toString();
    size_t cursor = event.cursor();
    if (inputPanel.clientPreedit().toString() != clientPreedit.toString() ||
        inputPanel.clientPreedit().cursor() != clientPreedit.cursor() ||
        cursor > utf8::length(preedit)) {
        InputMethodEngineV3::invokeActionImpl(entry, event);
        return;
    }

    event.filter();
    state->commitEvidence_.reset();

    auto preeditWithCursor = context.preeditWithCursor();
    auto selectedSentence = context.selectedSentence();
    // The logic here need to match ::preedit()
    switch (*config_.preeditMode) {
    case PreeditMode::No:
        break;
    case PreeditMode::ComposingPinyin:
        if (utf8::length(selectedSentence) > cursor) {
            // If cursor is with in selected sentence range, cancel until cursor
            // is covered.
            do {
                context.cancel();
            } while (utf8::length(context.selectedSentence()) > cursor);
            context.setCursor(context.selectedLength());
        } else {
            // If cursor is with in the pinyin range, move to the left most and
            // then move it around. This is a easy way to cover Shuangpin and
            // Preedit Mode difference. setCursor should be cheap operation if
            // it does not cancel any selection.
            context.setCursor(context.selectedLength());
            while (context.cursor() < context.size()) {
                auto [preeditText, preeditCursor] = context.preeditWithCursor();
                if (utf8::length(preeditText.begin(),
                                 preeditText.begin() + preeditCursor) <
                    cursor) {
                    state->context_.setCursor(context.cursor() + 1);
                } else {
                    break;
                }
            }
            auto [preeditText, preeditCursor] = context.preeditWithCursor();
            if (utf8::length(preeditText.begin(),
                             preeditText.begin() + preeditCursor) > cursor) {
                state->context_.setCursor(context.cursor() - 1);
            }
        }
        break;
    case PreeditMode::CommitPreview:
        if (utf8::length(selectedSentence) > cursor) {
            do {
                context.cancel();
            } while (utf8::length(context.selectedSentence()) > cursor);
        }
        break;
    }
    updateUI(inputContext);
}

void PinyinEngine::cloudPinyinSelected(InputContext *inputContext,
                                       const std::string &selected,
                                       const std::string &word) {
    auto *state = inputContext->propertyFor(&factory_);
    auto words = state->context_.selectedWordsWithPinyin();
    // This ensure us to convert pinyin to the right one.
    auto preedit = state->context_.preedit(libime::PinyinPreeditMode::RawText);
    // preedit is "selected sentence" + Pinyin.
    do {
        // Validate selected is still the same.
        if (!preedit.starts_with(selected)) {
            words.clear();
            break;
        }
        // Get segmented pinyin.
        preedit = preedit.substr(selected.size());
        auto pinyins = stringutils::split(preedit, " '");
        std::string_view wordView = word;
        // Check word length matches pinyin length.
        if (pinyins.empty() || pinyins.size() != utf8::length(word)) {
            break;
        }
        const auto &candidates = state->context_.candidates();
        auto pinyinsIter = pinyins.begin();
        auto pinyinsEnd = pinyins.end();
        if (!candidates.empty()) {
            const auto &bestSentence = candidates[0].sentence();
            auto iter = bestSentence.begin();
            auto end = bestSentence.end();
            while (iter != end) {
                auto consumed = wordView;
                if (!stringutils::consumePrefix(consumed, (*iter)->word())) {
                    break;
                }
                if (!(*iter)->word().empty()) {
                    PINYIN_DEBUG()
                        << "Cloud Pinyin can reuse segment " << (*iter)->word();
                    const auto *pinyinNode =
                        static_cast<const libime::PinyinLatticeNode *>(*iter);
                    words.push_back(libime::HistoryBigram::WordWithCode{
                        (*iter)->word(), pinyinNode->encodedPinyin()});
                    auto pinyinSize = pinyinNode->encodedPinyin().size() / 2;
                    if (pinyinSize &&
                        static_cast<size_t>(std::distance(
                            pinyinsIter, pinyinsEnd)) >= pinyinSize) {
                        pinyinsIter += pinyinSize;
                    } else {
                        break;
                    }
                }
                wordView = consumed;
                iter++;
            }
        }
        // if pinyin is not valid, it may throw
        try {
            if (utf8::length(wordView) == 1 &&
                std::ranges::all_of(
                    words, [](const libime::HistoryBigram::WordWithCode &w) {
                        return utf8::length(w.first) == 1;
                    })) {
                words = state->context_.selectedWordsWithPinyin();
                auto joined =
                    stringutils::join(pinyins.begin(), pinyins.end(), "'");
                auto encodedPinyin =
                    libime::PinyinEncoder::encodeFullPinyinWithFlags(
                        joined, libime::PinyinFuzzyFlag::VE_UE);
                words.push_back(libime::HistoryBigram::WordWithCode{
                    std::string(word),
                    std::string(encodedPinyin.data(), encodedPinyin.size())});
                ime_->dict()->addWord(libime::PinyinDictionary::UserDict,
                                      joined, word);
            } else {
                if (state->context_.useShuangpin()) {
                    bool end = false;
                    for (auto &sppinyin :
                         MakeIterRange(pinyinsIter, pinyinsEnd)) {
                        // Likely something goes wrong.
                        if (sppinyin.size() > 2) {
                            end = true;
                            break;
                        }
                        sppinyin = libime::PinyinEncoder::shuangpinToPinyin(
                            sppinyin, *ime_->shuangpinProfile());
                        if (sppinyin.empty()) {
                            end = true;
                            break;
                        }
                    }
                    if (end) {
                        break;
                    }
                }
                auto joined = stringutils::join(pinyinsIter, pinyinsEnd, "'");
                PINYIN_DEBUG()
                    << "Cloud pinyin saves word: " << wordView << " " << joined;
                auto encodedPinyin =
                    libime::PinyinEncoder::encodeFullPinyinWithFlags(
                        joined, libime::PinyinFuzzyFlag::VE_UE);
                ime_->dict()->addWord(libime::PinyinDictionary::UserDict,
                                      joined, wordView);
                words.push_back(libime::HistoryBigram::WordWithCode{
                    std::string(wordView),
                    std::string(encodedPinyin.data(), encodedPinyin.size())});
            }
            ime_->model()->history().addWithCode(words);
        } catch (const std::exception &e) {
            PINYIN_DEBUG() << "Failed to save cloudpinyin: " << e.what();
        }
    } while (0);
    state->context_.clear();
    inputContext->commitString(selected + word);
    inputContext->inputPanel().reset();
    if (*config_.keepCurrentContext) {
        state->context_.appendContextWordsWithPinyin(words);
    }
    if (*config_.predictionEnabled) {
        state->predictWords_ = std::move(words);
        updatePredict(inputContext);
    }
    inputContext->updatePreedit();
    inputContext->updateUserInterface(UserInterfaceComponent::InputPanel);
}

} // namespace fcitx
