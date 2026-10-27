/*
 * SPDX-FileCopyrightText: 2017-2017 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>
#include <memory>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <stdexcept>
#include <tuple>
#include <unordered_set>
#include <vector>
#include <fcitx-utils/log.h>
#include "libime/core/historybigram.h"
#include "libime/core/lattice.h"
#include "libime/core/userlanguagemodel.h"
#include "libime/pinyin/pinyincontext.h"
#include "libime/pinyin/pinyindecoder.h"
#include "libime/pinyin/pinyindictionary.h"
#include "libime/pinyin/pinyinencoder.h"
#include "libime/pinyin/pinyinime.h"
#include "libime/pinyin/pinyincorrectionprofile.h"
#include "libime/pinyin/shuangpinprofile.h"
#include "testdir.h"

using namespace libime;

namespace {

void checkCandidateSet(const PinyinContext &context) {
    std::unordered_set<std::string> candidates;
    for (const auto &candidate : context.candidates()) {
        candidates.insert(candidate.toString());
    }

    FCITX_ASSERT(candidates == context.candidateSet());
}

void checkCandidatesToCursorSet(const PinyinContext &context) {
    std::unordered_set<std::string> candidates;
    for (const auto &candidate : context.candidatesToCursor()) {
        candidates.insert(candidate.toString());
    }

    FCITX_ASSERT(candidates == context.candidatesToCursorSet());
}

size_t candidateIndex(const PinyinContext &context, std::string_view text,
                      std::string_view pinyin = "") {
    const auto &candidates = context.candidatesToCursor();
    for (size_t i = 0; i < candidates.size(); ++i) {
        if (candidates[i].toString() == text &&
            (pinyin.empty() || context.candidateFullPinyin(candidates[i]) == pinyin)) {
            return i;
        }
    }
    FCITX_ASSERT(false) << "Missing candidate: " << text << " " << pinyin;
    return candidates.size();
}

std::string encoded(std::string_view pinyin) {
    auto code = PinyinEncoder::encodeFullPinyin(pinyin);
    return {code.data(), code.size()};
}

bool sameFeature(const PinyinCandidateFeature &a, const PinyinCandidateFeature &b) {
    return std::tie(a.input, a.text, a.encodedPinyin, a.kind, a.from, a.to,
                    a.baseScore, a.originalOrder) ==
           std::tie(b.input, b.text, b.encodedPinyin, b.kind, b.from, b.to,
                    b.baseScore, b.originalOrder) &&
           a.parts.size() == b.parts.size() &&
           std::equal(a.parts.begin(), a.parts.end(), b.parts.begin(), sameFeature);
}

void checkParts(const PinyinCandidateFeature &whole) {
    FCITX_ASSERT(!whole.parts.empty() && whole.parts.size() <= 35);
    size_t from = whole.from;
    std::string input, text, code;
    for (const auto &part : whole.parts) {
        FCITX_ASSERT(part.parts.empty());
        FCITX_ASSERT(part.from == from && part.to > part.from && part.to <= whole.to);
        FCITX_ASSERT(part.input.size() == part.to - part.from && part.encodedPinyin.size() == 2);
        input += part.input;
        text += part.text;
        code += part.encodedPinyin;
        from = part.to;
    }
    FCITX_ASSERT(from == whole.to && input == whole.input && text == whole.text &&
                 code == whole.encodedPinyin);
}

// This is the query C can reconstruct from a reliable contiguous atom window.
bool matchesWindow(const PinyinCandidateFeature &candidate,
                   const PinyinCandidateFeature &span) {
    for (size_t i = 0; i < candidate.parts.size(); ++i) {
        std::string input, text, code;
        for (size_t j = i; j < candidate.parts.size(); ++j) {
            const auto &part = candidate.parts[j];
            input += part.input;
            text += part.text;
            code += part.encodedPinyin;
            if (candidate.parts[i].from == span.from && part.to == span.to &&
                input == span.input && text == span.text && code == span.encodedPinyin) {
                return true;
            }
        }
    }
    return false;
}

std::vector<PinyinCandidateFeature> features(const PinyinContext &context) {
    std::vector<PinyinCandidateFeature> result;
    for (size_t i = 0; i < context.candidatesToCursor().size(); ++i) {
        result.push_back(context.candidateFeatureToCursor(i));
    }
    return result;
}

// A deterministic model whose EOS reverses the ranking of a dictionary word
// and a two-node sentence. Two histories share the same 好 lattice node, so
// replaying its cached best-parent state also gives a detectably wrong result.
class RankingLanguageModel final : public UserLanguageModel {
public:
    enum : WordIndex { Unknown, BOS, EOS, Ni, NiAlternative, Hao, NiHaoAlternative, Ma };

    RankingLanguageModel() { setUnknownPenalty(-18.0F); }
    WordIndex beginSentence() const override { return BOS; }
    WordIndex endSentence() const override { return EOS; }
    WordIndex unknown() const override { return Unknown; }
    const State &beginState() const override { return empty_; }
    const State &nullState() const override { return empty_; }
    WordIndex index(std::string_view word) const override {
        if (word == "你") { return Ni; }
        if (word == "拟") { return NiAlternative; }
        if (word == "好") { return Hao; }
        if (word == "你号") { return NiHaoAlternative; }
        if (word == "吗") { return Ma; }
        return Unknown;
    }
    bool isUnknown(WordIndex idx, std::string_view) const override {
        return idx == Unknown;
    }
    float score(const State &state, const WordNode &word, State &out) const override {
        out = state;
        out[1] = state[0];
        out[0] = static_cast<char>(word.idx());
        switch (word.idx()) {
        case Ni: return -2.0F;
        case NiAlternative: return -1.0F;
        case Hao: return state[0] == Ni ? -1.0F : -3.0F;
        case NiHaoAlternative: return -1.0F;
        case Ma: return state[0] == Hao ? -0.5F : -6.0F;
        case EOS:
            FCITX_ASSERT(word.word().empty()); // Same empty word as decoder EOS.
            if (state[0] == Hao) { return state[1] == Ni ? -0.5F : -2.0F; }
            return state[0] == Ma ? -0.25F : -6.0F;
        default: return -18.0F;
        }
    }

private:
    State empty_{};
};

void testRankingBaseScore() {
    PinyinIME ime(std::make_unique<PinyinDictionary>(),
                  std::make_unique<RankingLanguageModel>());
    for (const auto &[pinyin, word, cost] :
         std::vector<std::tuple<std::string, std::string, float>>{
             {"ni", "你", -0.25F}, {"ni", "拟", -0.5F},
             {"hao", "好", -0.125F}, {"ni'hao", "你号", -0.5F},
             {"ma", "吗", -0.25F}}) {
        ime.dict()->addWord(PinyinDictionary::SystemDict, pinyin, word, cost);
    }
    ime.setWordCandidateLimit(0);
    PinyinContext c(&ime);
    auto close = [](float actual, float expected) {
        FCITX_ASSERT(std::abs(actual - expected) < 0.0001F) << actual << " != " << expected;
    };
    auto checkRanges = [&c] {
        const auto current = features(c);
        for (size_t i = 1; i < current.size(); ++i) {
            FCITX_ASSERT(current[i - 1].to >= current[i].to);
        }
        checkCandidatesToCursorSet(c);
    };
    c.type("nihao");
    const auto plain = features(c);
    FCITX_ASSERT(plain.front().text == "你好" && plain.front().originalOrder == 0);
    auto defaultIndex = candidateIndex(c, "你好");
    auto alternativeIndex = candidateIndex(c, "你号");
    close(c.candidates()[defaultIndex].score(), -3.875F);
    close(c.candidates()[alternativeIndex].score(), -1.5F);
    close(c.candidateFeatureToCursor(defaultIndex).baseScore, -3.875F);
    close(c.candidateFeatureToCursor(alternativeIndex).baseScore, -7.5F);
    // Before EOS the alternative wins; with EOS the decoder default wins.
    FCITX_ASSERT(c.candidates()[alternativeIndex].score() > c.candidates()[defaultIndex].score());
    FCITX_ASSERT(plain[defaultIndex].baseScore > plain[alternativeIndex].baseScore);
    std::vector<float> originalScores;
    std::vector<SentenceResult::Sentence> originalPaths;
    for (const auto &candidate : c.candidates()) {
        originalScores.push_back(candidate.score());
        originalPaths.push_back(candidate.sentence());
    }
    auto checkIdentity = [&] {
        const auto current = features(c);
        FCITX_ASSERT(current.size() == plain.size());
        for (size_t i = 0; i < current.size(); ++i) {
            const auto old = std::find_if(plain.begin(), plain.end(), [&](const auto &f) {
                return f.originalOrder == current[i].originalOrder;
            });
            FCITX_ASSERT(old != plain.end() && sameFeature(*old, current[i]));
            const auto oldIndex = static_cast<size_t>(old - plain.begin());
            FCITX_ASSERT(c.candidates()[i].score() == originalScores[oldIndex]);
            FCITX_ASSERT(c.candidates()[i].sentence() == originalPaths[oldIndex]);
        }
        checkRanges();
    };
    c.setCandidateScoreProvider([](const auto &) { return 0.0F; });
    for (size_t i = 0; i < plain.size(); ++i) {
        FCITX_ASSERT(sameFeature(c.candidateFeatureToCursor(i), plain[i]));
    }
    checkIdentity();
    const auto plainPreedit = c.preedit();
    for (const auto &weaklyLearned : {"你好", "你号"}) {
        c.setCandidateScoreProvider([weaklyLearned](const auto &f) {
            return f.text == weaklyLearned ? 0.001F : 0.0F;
        });
        FCITX_ASSERT(c.sentence() == "你好" && c.preedit() == plainPreedit);
        checkIdentity();
    }
    c.setCandidateScoreProvider([](const auto &f) { return f.text == "你号" ? 8.0F : 0.0F; });
    FCITX_ASSERT(c.candidates().front().toString() == "你号");
    checkIdentity();
    auto shownDefault = plain.front();
    c.selectCandidatesToCursor(0, PinyinSelectionIntent::ExplicitAlternative, shownDefault);
    FCITX_ASSERT(c.selected() && c.selectedFullPinyin() == "ni'hao");
    FCITX_ASSERT(c.learningSpans().back().chosen.text == "号");
    c.clear();
    c.setCandidateScoreProvider({});

    // A real non-best n-best parent must be replayed, including the final EOS.
    ime.setNBest(2);
    c.type("nihao");
    auto nbestIndex = candidateIndex(c, "拟好");
    const auto &nbest = c.candidates()[nbestIndex];
    FCITX_ASSERT(nbest.sentence().size() == 2 && nbest.sentence().front()->word() == "拟");
    FCITX_ASSERT(nbest.sentence().back()->prev()->word() == "你");
    close(nbest.score(), -5.125F); // Decoder uses the shared node's best state for EOS.
    close(c.candidateFeatureToCursor(nbestIndex).baseScore, -6.625F);
    c.setCandidateScoreProvider([](const auto &f) { return f.text == "你好" ? 0.001F : 0.0F; });
    FCITX_ASSERT(c.candidates().front().toString() == "你好");
    nbestIndex = candidateIndex(c, "拟好");
    close(c.candidates()[nbestIndex].score(), -5.125F);
    close(c.candidateFeatureToCursor(nbestIndex).baseScore, -6.625F);
    c.clear();
    c.setCandidateScoreProvider({});
    ime.setNBest(1);

    // Prefixes keep costs and distance penalties, never EOS, even at the cursor.
    c.type("nihaoma");
    FCITX_ASSERT(c.candidates().front().toString() == "你好吗");
    auto prefixIndex = candidateIndex(c, "你号");
    close(c.candidateFeatureToCursor(prefixIndex).baseScore, -11.5F);
    close(c.candidates()[prefixIndex].score(), -11.5F);
    const auto allInputPrefix = c.candidateFeatureToCursor(prefixIndex);
    c.setCursor(5);
    const auto plainCursor = features(c);
    FCITX_ASSERT(plainCursor.front().text == "你号" && plainCursor.front().to == 5);
    close(plainCursor.front().baseScore, -11.5F);
    close(c.candidatesToCursor().front().score(), -1.5F);
    c.setCandidateScoreProvider([](const auto &) { return 0.0F; });
    const auto zeroCursor = features(c);
    FCITX_ASSERT(zeroCursor.size() == plainCursor.size());
    for (size_t i = 0; i < plainCursor.size(); ++i) {
        FCITX_ASSERT(sameFeature(zeroCursor[i], plainCursor[i]));
    }
    c.setCandidateScoreProvider([](const auto &f) { return f.text == "你号" ? 0.001F : 0.0F; });
    FCITX_ASSERT(c.candidatesToCursor().front().toString() == "你号");
    FCITX_ASSERT(c.candidates().front().toString() == "你好吗");
    checkRanges();
    c.setCursor(c.size());
    c.setCandidateScoreProvider([](const auto &f) {
        return f.text == "你好" ? 2.0F : f.text == "你" ? 16.0F : 0.0F;
    });
    FCITX_ASSERT(c.candidates().front().toString() == "你好吗");
    checkRanges();
    c.setCursor(5);
    FCITX_ASSERT(c.candidatesToCursor().front().toString() == "你好");
    close(c.candidateFeatureToCursor(0).baseScore, -13.375F);
    FCITX_ASSERT(c.candidateFeatureToCursor(0).to == 5);
    prefixIndex = candidateIndex(c, "你号");
    close(c.candidateFeatureToCursor(prefixIndex).baseScore, allInputPrefix.baseScore);
    checkRanges();
    c.selectCandidatesToCursor(0);
    FCITX_ASSERT(c.selectedLength() == 5 && !c.selected());
    c.setCursor(c.size());
    auto suffix = c.candidateFeatureToCursor(0);
    FCITX_ASSERT(suffix.from == 5 && suffix.to == 7 && suffix.text == "吗");
    close(suffix.baseScore, -1.0F); // Selected 好 state, node cost and EOS all remain.
    c.selectCandidatesToCursor(0);
    FCITX_ASSERT(c.selected() && c.selectedSentence() == "你好吗");
    c.clear();
    c.setCandidateScoreProvider({});
    c.setContextWords({"拟"});
    c.type("hao");
    close(c.candidateFeatureToCursor(0).baseScore, -5.125F);
}

void testCompleteSingleSyllableRanking() {
    PinyinIME ime(std::make_unique<PinyinDictionary>(),
                  std::make_unique<RankingLanguageModel>());
    for (const auto &[pinyin, word, cost] :
         std::vector<std::tuple<std::string, std::string, float>>{
             {"lin", "林", -2.0F}, {"lin", "临", -3.0F}, {"lin", "邻", -4.0F},
             {"li'ning", "李宁", 0.0F}, {"li'na", "李娜", -0.1F},
             {"li'nan", "李楠", -0.2F}, {"li'nian", "理念", -0.3F},
             {"ni", "你", 0.0F}, {"ma", "吗", 0.0F},
             {"xian", "先", -2.0F}, {"xi'an", "西安", 0.0F}}) {
        ime.dict()->addWord(PinyinDictionary::SystemDict, pinyin, word, cost);
    }
    ime.setWordCandidateLimit(0);
    ime.setFuzzyFlags({PinyinFuzzyFlag::Inner, PinyinFuzzyFlag::InnerShort});
    PinyinContext c(&ime);
    auto checkLin = [&] {
        const auto current = features(c);
        bool seenSplit = false;
        size_t fullCount = 0;
        for (const auto &f : current) {
            if (f.to != c.cursor()) {
                continue;
            }
            const bool full = f.kind == PinyinInputKind::Full &&
                              f.encodedPinyin == encoded("lin");
            if (full) {
                FCITX_ASSERT(!seenSplit);
                ++fullCount;
            } else {
                seenSplit = true;
            }
        }
        FCITX_ASSERT(fullCount == 3 && seenSplit);
        for (const auto &word : {"李宁", "李娜", "李楠", "理念"}) {
            const auto index = candidateIndex(c, word);
            FCITX_ASSERT(index >= fullCount);
            FCITX_ASSERT(c.candidateFeatureToCursor(index).kind == PinyinInputKind::Mixed);
        }
        checkCandidateSet(c);
        checkCandidatesToCursorSet(c);
    };
    c.type("lin");
    checkLin();
    FCITX_ASSERT(c.sentence() == "林" && c.preedit() == "lin");
    FCITX_ASSERT(c.candidateFeatureToCursor(0).originalOrder != 0);
    c.setCandidateScoreProvider([](const auto &) { return 0.0F; });
    checkLin();
    FCITX_ASSERT(c.sentence() == "林" && c.preedit() == "lin");
    c.setCandidateScoreProvider([](const auto &f) {
        return f.kind == PinyinInputKind::Mixed ? 16.0F : 0.0F;
    });
    checkLin();
    FCITX_ASSERT(c.sentence() == "林" && c.preedit() == "lin");
    c.setCandidateScoreProvider([](const auto &f) {
        return f.text == "临" ? 16.0F : 0.0F;
    });
    checkLin();
    FCITX_ASSERT(c.sentence() == "临" && c.preedit() == "lin");
    c.clear();
    c.setCandidateScoreProvider({});

    // Explicit splitting and ordinary abbreviations remain selectable.
    c.type("li'n");
    FCITX_ASSERT(c.sentence() == "李宁" && c.preedit() == "li ' n");
    c.clear();
    c.type("ln");
    FCITX_ASSERT(c.sentence() == "李宁");
    FCITX_ASSERT(c.candidateFeatureToCursor(0).kind == PinyinInputKind::Abbreviated);
    c.clear();
    c.type("xian");
    FCITX_ASSERT(c.sentence() == "先" && c.preedit() == "xian");
    candidateIndex(c, "西安", "xi'an");
    c.clear();
    c.type("xi'an");
    FCITX_ASSERT(c.sentence() == "西安");
    c.clear();

    // Cursor-prefix ranking and the remaining input after selection use the
    // same rule, without promoting a shorter prefix over a complete sentence.
    c.type("linma");
    FCITX_ASSERT(c.candidateFeatureToCursor(0).to == c.size());
    c.setCursor(3);
    checkLin();
    FCITX_ASSERT(c.candidatesToCursor().front().toString() == "林");
    c.clear();
    c.type("ni'lin");
    c.selectCandidatesToCursor(candidateIndex(c, "你", "ni"));
    FCITX_ASSERT(c.selectedLength() == 2 && !c.selected());
    checkLin();
    FCITX_ASSERT(c.sentence() == "你林" && c.preedit() == "你' lin");
    c.selectCandidatesToCursor(0);
    FCITX_ASSERT(c.selected() && c.selectedSentence() == "你林");
    c.clear();
    ime.setWordCandidateLimit(1);
    c.type("lin");
    for (const auto &word : {"林", "临", "邻"}) {
        FCITX_ASSERT(candidateIndex(c, word, "lin") < 3);
    }
    FCITX_ASSERT(c.sentence() == "林" && c.preedit() == "lin");
    c.clear();
    ime.setWordCandidateLimit(0);
    ime.setFuzzyFlags(PinyinFuzzyFlag::None);
    c.type("lin");
    FCITX_ASSERT(c.sentence() == "林" && c.preedit() == "lin");
    c.clear();
    ime.setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        ShuangpinBuiltinProfile::Xiaohe));
    c.setUseShuangpin(true);
    c.type("lin");
    FCITX_ASSERT(c.sentence() == "李宁" && c.preedit() == "li n");

    // Also exercise the shipped dictionary and language model, with the
    // default finite candidate limit rather than only synthetic word scores.
    PinyinIME realIme(std::make_unique<PinyinDictionary>(),
                      std::make_unique<UserLanguageModel>(LIBIME_BINARY_DIR "/data/sc.lm"));
    realIme.dict()->load(PinyinDictionary::SystemDict, LIBIME_BINARY_DIR "/data/sc.dict",
                         PinyinDictFormat::Binary);
    realIme.setFuzzyFlags({PinyinFuzzyFlag::Inner, PinyinFuzzyFlag::InnerShort});
    PinyinContext real(&realIme);
    real.setCandidateScoreProvider([](const auto &f) {
        return f.kind == PinyinInputKind::Mixed ? 16.0F : 0.0F;
    });
    real.type("lin");
    bool seenSplit = false;
    for (const auto &f : features(real)) {
        if (f.to != real.size()) {
            continue;
        }
        const bool full = f.kind == PinyinInputKind::Full &&
                          f.encodedPinyin == encoded("lin");
        FCITX_ASSERT(!full || !seenSplit);
        seenSplit = seenSplit || !full;
    }
    FCITX_ASSERT(real.candidateFeatureToCursor(0).encodedPinyin == encoded("lin"));
    FCITX_ASSERT(real.preedit() == "lin");
    for (const auto &word : {"林", "临", "邻"}) {
        candidateIndex(real, word, "lin");
    }
}

void testPersonalization() {
    PinyinIME ime(std::make_unique<PinyinDictionary>(),
                  std::make_unique<UserLanguageModel>(LIBIME_BINARY_DIR "/data/sc.lm"));
    ime.dict()->load(PinyinDictionary::SystemDict, LIBIME_BINARY_DIR "/data/sc.dict",
                     PinyinDictFormat::Binary);
    ime.dict()->addWord(PinyinDictionary::SystemDict, "ni'hao", "你号");
    ime.dict()->addWord(PinyinDictionary::SystemDict, "xi'an", "西安");
    ime.dict()->addWord(PinyinDictionary::SystemDict, "xian", "先");
    ime.setNBest(2);
    ime.setFuzzyFlags(PinyinFuzzyFlag::Inner);
    PinyinContext c(&ime);

    // Owning features preserve raw boundaries and distinguish spelling kinds.
    for (const auto &[input, kind] : std::vector<std::pair<std::string, PinyinInputKind>>{
             {"ni'hao", PinyinInputKind::Full},
             {"nh", PinyinInputKind::Abbreviated}, {"ni'h", PinyinInputKind::Mixed}}) {
        c.type(input);
        auto f = c.candidateFeatureToCursor(candidateIndex(c, "你好", "ni'hao"));
        FCITX_ASSERT(f.kind == kind);
        FCITX_ASSERT(f.from == 0 && f.to == input.size());
        FCITX_ASSERT(f.encodedPinyin == encoded("ni'hao"));
        checkParts(f);
        FCITX_ASSERT(f.parts.size() == 2 && f.parts[0].text == "你" && f.parts[1].text == "好");
        FCITX_ASSERT(f.parts[0].encodedPinyin == encoded("ni") &&
                     f.parts[1].encodedPinyin == encoded("hao"));
        const auto boundary = input == "nh" ? 1U : 3U;
        FCITX_ASSERT(f.parts[0].from == 0 && f.parts[0].to == boundary &&
                     f.parts[1].from == boundary && f.parts[1].to == input.size());
        FCITX_ASSERT(f.parts[0].input == (input == "nh" ? "n" : "ni'") &&
                     f.parts[1].input == (input == "ni'hao" ? "hao" : "h"));
        c.clear();
        FCITX_ASSERT(f.text == "你好" && !f.input.empty());
    }

    // Providers run before the word limit; scores and original identities survive.
    c.type("nihaozhongguo");
    const auto oldFeatures = features(c);
    c.setCandidateScoreProvider({});
    const auto unchanged = features(c);
    FCITX_ASSERT(oldFeatures.size() == unchanged.size());
    for (size_t i = 0; i < unchanged.size(); ++i) {
        FCITX_ASSERT(sameFeature(oldFeatures[i], unchanged[i]));
    }
    // Installed zero providers retain the complete decoder default and its tail.
    const auto plainDefault = unchanged.front();
    const auto plainSentence = c.sentence();
    const auto plainPreedit = c.preedit(PinyinPreeditMode::RawText);
    c.setCandidateScoreProvider([](const auto &) { return 16.0F; });
    const auto fullBonusFeatures = features(c);
    for (const auto &f : oldFeatures) {
        if (f.originalOrder < 2) {
            FCITX_ASSERT(std::ranges::any_of(fullBonusFeatures, [&](const auto &current) {
                return sameFeature(f, current);
            }));
        }
    }
    c.setCandidateScoreProvider([](const auto &) { return 0.0F; });
    FCITX_ASSERT(sameFeature(c.candidateFeatureToCursor(0), plainDefault));
    FCITX_ASSERT(plainDefault.to == c.size());
    FCITX_ASSERT(c.sentence() == plainSentence && c.preedit(PinyinPreeditMode::RawText) == plainPreedit);
    c.setCursor(c.size() - 1);
    FCITX_ASSERT(c.pinyinAfterCursor() == static_cast<int>(c.size()));
    FCITX_ASSERT(c.pinyinBeforeCursor() == 10);
    c.setCursor(c.size());
    c.selectCandidatesToCursor(0); // CommitDefault's libime path consumes all input.
    FCITX_ASSERT(c.selected() && c.selectedLength() == c.size());
    c.cancel();
    FCITX_ASSERT(c.learningSpans().empty());
    c.clear();
    ime.setWordCandidateLimit(1);
    std::vector<PinyinCandidateFeature> scored;
    c.setCandidateScoreProvider([&scored](const auto &f) {
        scored.push_back(f);
        return f.text == "你号" ? std::numeric_limits<float>::max() : 0.0F;
    });
    c.type("nihaozhongguo");
    FCITX_ASSERT(scored.size() > c.candidates().size());
    // Prefix bonuses cannot change the full range, or the zero-bonus n-best default.
    FCITX_ASSERT(sameFeature(c.candidateFeatureToCursor(0), plainDefault));
    FCITX_ASSERT(c.candidateFeatureToCursor(0).to == c.size());
    auto ranked = features(c);
    for (const auto &f : oldFeatures) {
        if (f.originalOrder < 2) {
            FCITX_ASSERT(std::ranges::any_of(ranked, [&](const auto &current) {
                return sameFeature(f, current);
            }));
        }
    }
    checkCandidateSet(c);
    c.clear();
    ime.setWordCandidateLimit(0);
    scored.clear();
    c.type("nihaozhongguo");
    auto boosted = candidateIndex(c, "你号", "ni'hao");
    auto boostedFeature = c.candidateFeatureToCursor(boosted);
    FCITX_ASSERT(boosted > 0 && boostedFeature.to == 5);
    // Replace the old cross-consumption maximum assertion with a range maximum.
    const PinyinCandidateFeature *bestPrefix = nullptr;
    auto score = [](const auto &f) {
        return static_cast<double>(f.baseScore) + (f.text == "你号" ? 16 : 0);
    };
    for (const auto &f : scored) {
        if (f.to == 5 && (!bestPrefix || score(f) > score(*bestPrefix))) {
            bestPrefix = &f;
        }
    }
    FCITX_ASSERT(bestPrefix);
    ranked = features(c);
    auto firstPrefix = std::find_if(ranked.begin(), ranked.end(), [](const auto &f) { return f.to == 5; });
    FCITX_ASSERT(firstPrefix != ranked.end() && sameFeature(*firstPrefix, *bestPrefix));
    for (size_t i = 1; i < ranked.size(); ++i) {
        FCITX_ASSERT(ranked[i - 1].to >= ranked[i].to);
    }
    FCITX_ASSERT(c.candidateFeatureToCursor(0).to == c.size());
    FCITX_ASSERT(c.preedit(PinyinPreeditMode::RawText) == plainPreedit);

    // The lattice prefix at the cursor cannot bypass personalization ranking.
    c.setCursor(5);
    scored.clear();
    auto cursorFeatures = features(c);
    FCITX_ASSERT(!scored.empty());
    const PinyinCandidateFeature *cursorBest = nullptr;
    for (const auto &f : scored) {
        if (f.to == 5 && (!cursorBest || score(f) > score(*cursorBest))) {
            cursorBest = &f;
        }
    }
    FCITX_ASSERT(cursorBest && sameFeature(cursorFeatures.front(), *cursorBest));
    for (const auto &f : cursorFeatures) {
        FCITX_ASSERT(f.to <= 5 && f.input.size() == f.to - f.from);
    }
    checkCandidatesToCursorSet(c);
    c.setCursor(4); // Inside hao: the complete cursor group ends at aligned 5.
    FCITX_ASSERT(c.candidateFeatureToCursor(0).to == 5);
    c.selectCandidatesToCursor(0);
    FCITX_ASSERT(c.selectedLength() == 5 && !c.selected());
    c.setCursor(c.size());
    FCITX_ASSERT(c.candidateFeatureToCursor(0).from == 5 &&
                 c.candidateFeatureToCursor(0).to == c.size());
    FCITX_ASSERT(c.pinyinAfterCursor() == -1);
    FCITX_ASSERT(c.pinyinBeforeCursor() == 10);
    c.selectCandidatesToCursor(0);
    FCITX_ASSERT(c.selected());
    c.cancel(); // Suffix evidence is gone; retained prefix is unaffected.
    FCITX_ASSERT(c.selectedLength() == 5 && c.learningSpans().size() == 1);
    c.cancel();
    FCITX_ASSERT(c.selectedLength() == 0 && c.learningSpans().empty());
    c.clear();
    c.setCandidateScoreProvider({});
    ime.setWordCandidateLimit(0);

    // NaN/infinity add nothing; a repeated synchronous ranking is stable.
    c.type("nihao");
    c.setCandidateScoreProvider([](const auto &) { return 0.0F; });
    const auto zeroFeatures = features(c);
    for (auto invalid : {std::numeric_limits<float>::infinity(),
                         -std::numeric_limits<float>::infinity(),
                         std::numeric_limits<float>::quiet_NaN()}) {
        c.setCandidateScoreProvider([invalid](const auto &) { return invalid; });
        auto current = features(c);
        FCITX_ASSERT(current.size() == zeroFeatures.size());
        for (size_t i = 0; i < current.size(); ++i) {
            FCITX_ASSERT(sameFeature(current[i], zeroFeatures[i]));
        }
    }
    c.clear();
    c.type("ta");
    c.setCandidateScoreProvider([](const auto &f) {
        return std::abs(f.baseScore) <= 16 ? -f.baseScore : 0.0F;
    });
    size_t tied = 0, previousOrder = 0;
    for (const auto &f : features(c)) {
        if (std::abs(f.baseScore) <= 16) {
            FCITX_ASSERT(!tied || previousOrder < f.originalOrder);
            previousOrder = f.originalOrder;
            ++tied;
        }
    }
    FCITX_ASSERT(tied >= 2);
    c.clear();
    c.setCandidateScoreProvider({});
    c.type("nihao");

    // A whole-sentence alternative corrects only the changed syllable.
    auto shown = c.candidateFeatureToCursor(candidateIndex(c, "你好", "ni'hao"));
    auto alternative = c.candidateFeatureToCursor(candidateIndex(c, "你号", "ni'hao"));
    checkParts(alternative);
    c.selectCandidatesToCursor(candidateIndex(c, "你号", "ni'hao"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    auto spans = c.learningSpans();
    FCITX_ASSERT(spans.size() == 2);
    FCITX_ASSERT(spans[0].chosen.text == "你" &&
                 spans[0].intent == PinyinSelectionIntent::ExplicitDefault);
    FCITX_ASSERT(spans[1].chosen.text == "号" && spans[1].chosen.input == "hao" &&
                 spans[1].chosen.from == 2 && spans[1].chosen.to == 5 &&
                 spans[1].chosen.encodedPinyin == encoded("hao") &&
                 spans[1].intent == PinyinSelectionIntent::ExplicitAlternative);
    for (const auto &span : spans) {
        checkParts(span.chosen);
        FCITX_ASSERT(span.chosen.parts.size() == 1 && matchesWindow(alternative, span.chosen));
    }
    auto retainedSpans = spans;
    const auto snapshots = c.selectionSnapshots();
    FCITX_ASSERT(snapshots.size() == 1);
    FCITX_ASSERT(snapshots[0].chosen.text == "你号");
    FCITX_ASSERT(snapshots[0].shownDefault.text == "你好");
    FCITX_ASSERT(snapshots[0].intent == PinyinSelectionIntent::ExplicitAlternative);
    c.cancel();
    FCITX_ASSERT(c.selectionSnapshots().empty());
    FCITX_ASSERT(snapshots[0].chosen.text == "你号");
    FCITX_ASSERT(c.learningSpans().empty());
    FCITX_ASSERT(retainedSpans[1].chosen.parts.front().text == "号");
    c.selectCandidatesToCursor(candidateIndex(c, "你好", "ni'hao"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    FCITX_ASSERT(std::ranges::none_of(c.learningSpans(), [](const auto &span) {
        return span.intent == PinyinSelectionIntent::ExplicitAlternative;
    }));
    c.setCursor(1); // Cursor edits retract selected evidence.
    FCITX_ASSERT(c.learningSpans().empty());
    c.clear();

    // Adjacent corrected atoms merge to a local span with exactly its own parts.
    ime.dict()->addWord(PinyinDictionary::SystemDict, "ni'hao'zhong'guo", "你好中国");
    ime.dict()->addWord(PinyinDictionary::SystemDict, "ni'hao'zhong'guo", "你号钟国");
    c.type("nihaozhongguo");
    shown = c.candidateFeatureToCursor(candidateIndex(c, "你好中国", "ni'hao'zhong'guo"));
    alternative = c.candidateFeatureToCursor(candidateIndex(c, "你号钟国", "ni'hao'zhong'guo"));
    checkParts(alternative);
    c.selectCandidatesToCursor(candidateIndex(c, "你号钟国", "ni'hao'zhong'guo"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    spans = c.learningSpans();
    FCITX_ASSERT(spans.size() == 3 && spans[1].chosen.text == "号钟");
    FCITX_ASSERT(spans[1].chosen.input == "haozhong" && spans[1].chosen.from == 2 &&
                 spans[1].chosen.to == 10 && spans[1].chosen.parts.size() == 2);
    for (const auto &span : spans) {
        checkParts(span.chosen);
        FCITX_ASSERT(matchesWindow(alternative, span.chosen));
    }
    c.clear();

    // Different segmentation and unknown displayed defaults downgrade safely.
    c.type("xian");
    shown = c.candidateFeatureToCursor(candidateIndex(c, "西安", "xi'an"));
    c.selectCandidatesToCursor(candidateIndex(c, "先", "xian"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    FCITX_ASSERT(c.learningSpans().front().intent == PinyinSelectionIntent::Passive);
    c.clear();
    c.type("nihao");
    shown = c.candidateFeatureToCursor(candidateIndex(c, "你好", "ni'hao"));
    shown.text = "unavailable default";
    c.selectCandidatesToCursor(candidateIndex(c, "你号", "ni'hao"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    FCITX_ASSERT(c.learningSpans().front().intent == PinyinSelectionIntent::Passive);
    c.clear();
    FCITX_ASSERT(c.learningSpans().empty());

    // Raw custom text has no invented pronunciation or strong phonetic feedback.
    c.type("nihao");
    shown = c.candidateFeatureToCursor(candidateIndex(c, "你好", "ni'hao"));
    c.selectCustom(5, "你号", "", PinyinSelectionIntent::ExplicitAlternative, shown);
    FCITX_ASSERT(c.selectionSnapshots().size() == 1);
    FCITX_ASSERT(c.selectionSnapshots()[0].intent == PinyinSelectionIntent::ExplicitAlternative);
    FCITX_ASSERT(c.selectionSnapshots()[0].chosen.text == "你号");
    FCITX_ASSERT(c.learningSpans().front().chosen.encodedPinyin.empty());
    FCITX_ASSERT(c.learningSpans().front().chosen.parts.empty());
    FCITX_ASSERT(c.learningSpans().front().intent == PinyinSelectionIntent::Passive);
    c.erase(1, 2);
    FCITX_ASSERT(c.learningSpans().empty());
    c.clear();
    c.type("nihao");
    bool rejected = false;
    try { c.selectCustom(6, "bad"); } catch (const std::out_of_range &) { rejected = true; }
    FCITX_ASSERT(rejected && c.learningSpans().empty());
    c.clear();

    // Retained prefix spans keep absolute input ranges until that prefix is edited.
    c.type("nihaozhongguo");
    auto prefixIndex = candidateIndex(c, "你好", "ni'hao");
    shown = c.candidateFeatureToCursor(prefixIndex);
    c.selectCandidatesToCursor(prefixIndex, PinyinSelectionIntent::ExplicitDefault, shown);
    FCITX_ASSERT(c.selectedLength() == 5 && c.learningSpans().size() == 1);
    auto suffix = c.candidateFeatureToCursor(candidateIndex(c, "中国", "zhong'guo"));
    FCITX_ASSERT(suffix.from == 5 && suffix.to == c.size() && suffix.input == "zhongguo");
    checkParts(suffix);
    FCITX_ASSERT(suffix.parts[0].from == 5 && suffix.parts[0].to == 10 &&
                 suffix.parts[0].input == "zhong" && suffix.parts[1].from == 10 &&
                 suffix.parts[1].to == 13 && suffix.parts[1].input == "guo");
    c.erase(7, 8);
    FCITX_ASSERT(c.learningSpans().size() == 1);
    c.erase(1, 2);
    FCITX_ASSERT(c.learningSpans().empty());
    c.clear();

    // A zero provider also preserves both effective ranges of a fuzzy reading.
    c.type("xian");
    std::unordered_set<size_t> ends;
    for (size_t i = 0; i < c.candidates().size(); ++i) {
        if (c.candidates()[i].toString() == "洗") { ends.insert(c.candidateFeatureToCursor(i).to); }
    }
    FCITX_ASSERT(ends.size() == 2);
    c.setCandidateScoreProvider([](const auto &) { return 0.0F; });
    std::unordered_set<size_t> rankedEnds;
    for (size_t i = 0; i < c.candidates().size(); ++i) {
        if (c.candidates()[i].toString() == "洗") { rankedEnds.insert(c.candidateFeatureToCursor(i).to); }
    }
    FCITX_ASSERT(rankedEnds == ends);
    c.clear();
    c.setCandidateScoreProvider({});

    // Deduplication and reordering retain two real readings of the same text.
    ime.dict()->addWord(PinyinDictionary::SystemDict, "si", "似");
    ime.dict()->addWord(PinyinDictionary::SystemDict, "shi", "似");
    ime.setFuzzyFlags(PinyinFuzzyFlag::S_SH);
    c.type("si");
    const auto si = c.candidateFeatureToCursor(candidateIndex(c, "似", "si"));
    const auto shi = c.candidateFeatureToCursor(candidateIndex(c, "似", "shi"));
    FCITX_ASSERT(si.encodedPinyin != shi.encodedPinyin);
    c.setCandidateScoreProvider([](const auto &f) {
        return f.encodedPinyin == encoded("shi") ? 8.0F : 0.0F;
    });
    auto selectedReading = c.candidateFeatureToCursor(candidateIndex(c, "似", "shi"));
    FCITX_ASSERT(sameFeature(shi, selectedReading));
    c.selectCandidatesToCursor(candidateIndex(c, "似", "shi"),
                              PinyinSelectionIntent::ExplicitAlternative, si);
    FCITX_ASSERT(c.selectedFullPinyin() == "shi");
    FCITX_ASSERT(c.learningSpans().front().chosen.encodedPinyin == encoded("shi"));
    c.clear();
    c.setCandidateScoreProvider({});

    // Shuangpin and correction are classified from the actual matched input.
    ime.setCorrectionProfile(std::make_shared<PinyinCorrectionProfile>(
        BuiltinPinyinCorrectionProfile::Qwerty));
    ime.setShuangpinProfile(std::make_shared<ShuangpinProfile>(
        ShuangpinBuiltinProfile::Xiaohe, ime.correctionProfile().get()));
    ime.setFuzzyFlags({PinyinFuzzyFlag::Inner, PinyinFuzzyFlag::Correction});
    c.setUseShuangpin(true);
    c.type("ni'hc");
    auto sp = c.candidateFeatureToCursor(candidateIndex(c, "你好", "ni'hao"));
    FCITX_ASSERT(sp.input == "ni'hc" && sp.kind == PinyinInputKind::Full);
    checkParts(sp);
    FCITX_ASSERT(sp.parts[0].from == 0 && sp.parts[0].to == 3 && sp.parts[0].input == "ni'" &&
                 sp.parts[1].from == 3 && sp.parts[1].to == 5 && sp.parts[1].input == "hc");
    c.clear();
    c.type("bkqiln");
    auto correction = c.candidateFeatureToCursor(candidateIndex(c, "冰淇淋", "bing'qi'lin"));
    FCITX_ASSERT(correction.kind == PinyinInputKind::Correction);
    checkParts(correction);
    FCITX_ASSERT(correction.parts[0].encodedPinyin == encoded("bing") &&
                 correction.parts[1].encodedPinyin == encoded("qi") &&
                 correction.parts[2].encodedPinyin == encoded("lin"));
    c.selectCandidatesToCursor(candidateIndex(c, "冰淇淋", "bing'qi'lin"),
                              PinyinSelectionIntent::ExplicitDefault, correction,
                              PinyinSelectionSource::DirectSelection);
    c.type("ni");
    const auto idx = candidateIndex(c, "你", "ni");
    c.selectCandidatesToCursor(idx, PinyinSelectionIntent::ExplicitDefault,
                               c.candidateFeatureToCursor(idx),
                               PinyinSelectionSource::DirectSelection);
    FCITX_ASSERT(c.selected() && c.selectionSnapshots().size() == 2 &&
                 !c.completedComposition());
}

// A single known atom with fixed scores; no sc.lm or learned history is needed.
class AtomLanguageModel final : public UserLanguageModel {
public:
    enum : WordIndex { Unknown, BOS, EOS, Na };

    AtomLanguageModel() { setUnknownPenalty(-18.0F); }
    WordIndex beginSentence() const override { return BOS; }
    WordIndex endSentence() const override { return EOS; }
    WordIndex unknown() const override { return Unknown; }
    const State &beginState() const override { return empty_; }
    const State &nullState() const override { return empty_; }
    WordIndex index(std::string_view word) const override {
        return word == "纳" ? Na : Unknown;
    }
    bool isUnknown(WordIndex idx, std::string_view) const override {
        return idx == Unknown;
    }
    float score(const State &state, const WordNode &word, State &out) const override {
        out = state;
        return word.idx() == EOS ? 0.0F : word.idx() == Na ? -1.0F : -18.0F;
    }

private:
    State empty_{};
};

void testSelectionSourcesAndCompletedComposition() {
    PinyinIME ime(std::make_unique<PinyinDictionary>(),
                  std::make_unique<AtomLanguageModel>());
    for (const auto &[pinyin, word] : std::vector<std::pair<std::string, std::string>>{
             {"hao", "好"}, {"de", "的"}, {"hao'de", "好的"},
             {"ni", "你"}, {"na", "纳"}}) {
        ime.dict()->addWord(PinyinDictionary::SystemDict, pinyin, word);
    }
    PinyinContext c(&ime);
    const auto choose = [&](std::string_view word, PinyinSelectionSource source,
                            PinyinSelectionIntent intent = PinyinSelectionIntent::ExplicitDefault) {
        const auto idx = candidateIndex(c, word);
        c.selectCandidatesToCursor(idx, intent, c.candidateFeatureToCursor(idx), source);
    };
    const auto checkWhole = [&](std::string_view input, PinyinInputKind kind) {
        const auto whole = c.completedComposition();
        FCITX_ASSERT(whole && c.selected());
        FCITX_ASSERT(whole->input == input && whole->text == "好的" &&
                     whole->encodedPinyin == encoded("hao'de") && whole->kind == kind &&
                     whole->from == 0 && whole->to == c.size() && whole->parts.empty());
    };

    // Both choices are visible defaults; only their sources express activity.
    c.type("hd");
    c.setCursor(1);
    FCITX_ASSERT(c.candidateFeatureToCursor(0).text == "好");
    choose("好", PinyinSelectionSource::DirectSelection);
    c.setCursor(c.size());
    FCITX_ASSERT(!c.completedComposition());
    choose("的", PinyinSelectionSource::DefaultAcceptance);
    checkWhole("hd", PinyinInputKind::Abbreviated);
    auto snapshots = c.selectionSnapshots();
    auto retainedWhole = c.completedComposition();
    FCITX_ASSERT(snapshots.size() == 2 &&
                 snapshots[0].source == PinyinSelectionSource::DirectSelection &&
                 snapshots[1].source == PinyinSelectionSource::DefaultAcceptance);
    c.cancel();
    FCITX_ASSERT(!c.completedComposition() && c.selectionSnapshots().size() == 1);
    choose("的", PinyinSelectionSource::Automatic);
    FCITX_ASSERT(!c.completedComposition());
    c.cancel();
    choose("的", PinyinSelectionSource::DirectSelection);
    checkWhole("hd", PinyinInputKind::Abbreviated);
    c.setCursor(0);
    FCITX_ASSERT(c.selectionSnapshots().empty() && !c.completedComposition());
    c.clear();
    FCITX_ASSERT(snapshots[0].chosen.text == "好" &&
                 snapshots[0].shownDefault.text == "好" &&
                 snapshots[0].chosen.input == "h" &&
                 snapshots[0].source == PinyinSelectionSource::DirectSelection &&
                 retainedWhole->text == "好的" && retainedWhole->parts.empty());

    // Weak default followed by a direct choice works, including mixed spelling.
    c.type("hao'd");
    choose("好", PinyinSelectionSource::DefaultAcceptance);
    choose("的", PinyinSelectionSource::DirectSelection);
    checkWhole("hao'd", PinyinInputKind::Mixed);
    c.erase(0, 1);
    FCITX_ASSERT(c.selectionSnapshots().empty() && !c.completedComposition());
    c.clear();

    // Legacy intent overloads and shownDefault never invent an active source.
    c.type("hd");
    auto idx = candidateIndex(c, "好");
    c.selectCandidatesToCursor(idx, PinyinSelectionIntent::ExplicitDefault,
                               c.candidateFeatureToCursor(idx));
    idx = candidateIndex(c, "的");
    c.selectCandidatesToCursor(idx, PinyinSelectionIntent::ExplicitAlternative,
                               c.candidateFeatureToCursor(idx));
    FCITX_ASSERT(c.selected() && !c.completedComposition());
    for (const auto &s : c.selectionSnapshots()) {
        FCITX_ASSERT(s.source == PinyinSelectionSource::Automatic);
    }
    c.clear();
    c.type("hd");
    choose("好", PinyinSelectionSource::DefaultAcceptance);
    choose("的", PinyinSelectionSource::DefaultAcceptance);
    FCITX_ASSERT(!c.completedComposition());
    c.clear();
    c.type("hd");
    choose("好", PinyinSelectionSource::Automatic);
    choose("的", PinyinSelectionSource::DirectSelection);
    FCITX_ASSERT(!c.completedComposition());
    c.clear();

    // A single actual selection with two lattice parts is not a composition.
    c.type("hd");
    choose("好的", PinyinSelectionSource::DirectSelection);
    FCITX_ASSERT(c.selected() && c.selectionSnapshots().size() == 1 &&
                 c.selectionSnapshots()[0].chosen.parts.size() == 2 &&
                 !c.completedComposition());
    c.clear();

    // Custom selections preserve sources but require real pronunciation evidence.
    for (const auto &code : {std::string(), encoded("ni"), std::string("!!")}) {
        c.type("hd");
        c.selectCustom(1, "好", code, PinyinSelectionIntent::ExplicitDefault, {},
                       PinyinSelectionSource::DirectSelection);
        choose("的", PinyinSelectionSource::DefaultAcceptance);
        FCITX_ASSERT(c.selected() && !c.completedComposition() &&
                     c.selectionSnapshots()[0].source == PinyinSelectionSource::DirectSelection);
        c.clear();
    }
    c.type("hd");
    c.selectCustom(1, "好", encoded("hao"), PinyinSelectionIntent::ExplicitDefault, {},
                   PinyinSelectionSource::DirectSelection);
    choose("的", PinyinSelectionSource::DefaultAcceptance);
    checkWhole("hd", PinyinInputKind::Abbreviated);
    c.clear();
    c.type("hd");
    c.selectCustom(1, "好", encoded("hao"));
    choose("的", PinyinSelectionSource::DirectSelection);
    FCITX_ASSERT(c.selectionSnapshots()[0].source == PinyinSelectionSource::Automatic &&
                 !c.completedComposition());
    c.clear();

    // Known readings for non-Han text still cannot form a learned Han word.
    ime.dict()->addWord(PinyinDictionary::SystemDict, "hao", "A");
    c.type("hd");
    choose("A", PinyinSelectionSource::DirectSelection);
    choose("的", PinyinSelectionSource::DefaultAcceptance);
    FCITX_ASSERT(!c.completedComposition());
    c.clear();

    for (const size_t length : {16U, 17U}) {
        c.type(std::string(length, 'n'));
        for (size_t i = 0; i < length; ++i) {
            choose("纳", PinyinSelectionSource::DirectSelection);
        }
        FCITX_ASSERT(c.selected() && c.completedComposition().has_value() == (length == 16));
        c.clear();
    }
    FCITX_ASSERT(c.selectionSnapshots().empty() && !c.completedComposition());
}

void testDianyingComposition() {
    // Real candidates with controlled atom boundaries, independent of sc.dict.
    const std::string dian = "\u7535", ying = "\u5f71", movie = dian + ying;
    PinyinIME ime(std::make_unique<PinyinDictionary>(),
                  std::make_unique<UserLanguageModel>(LIBIME_BINARY_DIR "/data/sc.lm"));
    for (const auto &[pinyin, word] : std::vector<std::pair<std::string, std::string>>{
             {"dian", dian}, {"ying", ying}, {"dian'ying", movie}}) {
        ime.dict()->addWord(PinyinDictionary::SystemDict, pinyin, word);
    }
    PinyinContext c(&ime);
    const auto selectDefault = [&](const std::string &word) {
        const auto index = candidateIndex(c, word);
        c.selectCandidatesToCursor(index, PinyinSelectionIntent::ExplicitDefault,
                                   c.candidateFeatureToCursor(index));
    };
    const auto checkWhole = [&](PinyinSelectionIntent intent) {
        FCITX_ASSERT(c.selected() && c.selectedSentence() == movie);
        const auto spans = c.learningSpans();
        FCITX_ASSERT(spans.size() == 3);
        const auto &whole = spans.back();
        FCITX_ASSERT(whole.chosen.from == 0 && whole.chosen.to == 8 &&
                     whole.chosen.input == "dianying" && whole.chosen.text == movie &&
                     whole.chosen.encodedPinyin == encoded("dian'ying") &&
                     whole.chosen.kind == PinyinInputKind::Full &&
                     whole.chosen.parts.empty() && whole.intent == intent);
        FCITX_ASSERT(spans[0].chosen.text == dian && spans[0].chosen.input == "dian" &&
                     spans[0].chosen.from == 0 && spans[0].chosen.to == 4 &&
                     spans[0].chosen.encodedPinyin == encoded("dian"));
        FCITX_ASSERT(spans[1].chosen.text == ying && spans[1].chosen.input == "ying" &&
                     spans[1].chosen.from == 4 && spans[1].chosen.to == 8 &&
                     spans[1].chosen.encodedPinyin == encoded("ying"));
        checkParts(spans[0].chosen);
        checkParts(spans[1].chosen);
        FCITX_ASSERT(spans[1].intent == PinyinSelectionIntent::ExplicitDefault);
    };

    c.type("dianying");
    auto shown = c.candidateFeatureToCursor(candidateIndex(c, movie, "dian'ying"));
    c.selectCandidatesToCursor(candidateIndex(c, dian, "dian"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    auto spans = c.learningSpans();
    FCITX_ASSERT(!c.selected() && c.selectedLength() == 4 && spans.size() == 1);
    FCITX_ASSERT(spans.front().chosen.text == dian &&
                 spans.front().intent == PinyinSelectionIntent::ExplicitDefault);
    selectDefault(ying);
    checkWhole(PinyinSelectionIntent::ExplicitAlternative);
    FCITX_ASSERT(c.learningSpans().front().intent == PinyinSelectionIntent::ExplicitDefault);

    c.cancel();
    FCITX_ASSERT(!c.selected() && c.learningSpans().size() == 1);
    c.cancelTill(0);
    FCITX_ASSERT(c.learningSpans().empty());
    // The single-character filter can make both selections visible defaults.
    selectDefault(dian);
    FCITX_ASSERT(c.learningSpans().size() == 1);
    selectDefault(ying);
    checkWhole(PinyinSelectionIntent::ExplicitAlternative);
    FCITX_ASSERT(c.learningSpans().front().intent == PinyinSelectionIntent::ExplicitDefault);
    c.clear();
    FCITX_ASSERT(c.learningSpans().empty());

    c.type("dianying");
    c.selectCandidatesToCursor(candidateIndex(c, dian),
                              PinyinSelectionIntent::ExplicitAlternative, {});
    FCITX_ASSERT(c.learningSpans().front().intent == PinyinSelectionIntent::Passive);
    selectDefault(ying);
    checkWhole(PinyinSelectionIntent::ExplicitDefault);
    FCITX_ASSERT(c.learningSpans().front().intent == PinyinSelectionIntent::Passive);
    // Cancelling the unreliable prefix and reselecting must replace its evidence.
    c.cancelTill(0);
    selectDefault(dian);
    selectDefault(ying);
    checkWhole(PinyinSelectionIntent::ExplicitAlternative);
    c.clear();

    c.type("dianying");
    c.selectCandidatesToCursor(candidateIndex(c, dian)); // Passive selection.
    selectDefault(ying);
    FCITX_ASSERT(c.selected() && c.learningSpans().size() == 2);
    FCITX_ASSERT(std::ranges::none_of(c.learningSpans(), [](const auto &span) {
        return span.intent == PinyinSelectionIntent::ExplicitAlternative;
    }));
    c.clear();

    // Phonetic text supplied without a matching candidate has no real parts.
    c.type("dianying");
    c.selectCustom(4, dian, encoded("tian"), PinyinSelectionIntent::ExplicitDefault, {});
    FCITX_ASSERT(c.learningSpans().front().chosen.parts.empty());
    selectDefault(ying);
    spans = c.learningSpans();
    FCITX_ASSERT(c.selected() && spans.size() == 3 && spans.back().chosen.parts.empty());
    FCITX_ASSERT(std::ranges::none_of(spans, [](const auto &span) {
        return span.intent == PinyinSelectionIntent::ExplicitAlternative;
    }));
    c.clear();

    // Clearing and choosing the complete default once must remain weak.
    c.type("dianying");
    selectDefault(movie);
    spans = c.learningSpans();
    FCITX_ASSERT(c.selected() && spans.size() == 1 && spans.front().chosen.text == movie &&
                 spans.front().intent == PinyinSelectionIntent::ExplicitDefault);
}

void testExplicitComposition() {
    // Only fixture words: sentence segmentation is independent of sc.dict contents.
    PinyinIME ime(std::make_unique<PinyinDictionary>(),
                  std::make_unique<UserLanguageModel>(LIBIME_BINARY_DIR "/data/sc.lm"));
    for (const auto &[pinyin, word] : std::vector<std::pair<std::string, std::string>>{
             {"na'he", "纳荷"}, {"lan'ze", "兰泽"}, {"ni'ou", "霓鸥"},
             {"na'he", "那喝"}, {"lan'ze", "蓝则"}, {"na", "纳"}}) {
        ime.dict()->addWord(PinyinDictionary::SystemDict, pinyin, word);
    }
    PinyinContext c(&ime);
    auto selectDefault = [&c](std::string_view word) {
        const auto index = candidateIndex(c, word);
        auto shown = c.candidateFeatureToCursor(index);
        c.selectCandidatesToCursor(index, PinyinSelectionIntent::ExplicitDefault, shown);
    };
    const std::string input = "nahelanzeniou", text = "纳荷兰泽霓鸥";
    const std::string pinyin = "na'he'lan'ze'ni'ou";
    c.type(input);
    c.selectCandidatesToCursor(0);
    FCITX_ASSERT(c.selected());
    const auto plainSentence = c.selectedSentence();
    c.learn({true, false});
    FCITX_ASSERT(!ime.dict()->lookupWord(PinyinDictionary::UserDict, pinyin, plainSentence));
    c.clear();
    c.type(input);
    selectDefault("纳荷");
    FCITX_ASSERT(c.learningSpans().size() == 1);
    c.cancelTill(0);
    FCITX_ASSERT(c.learningSpans().empty());
    selectDefault("纳荷");
    selectDefault("兰泽");
    selectDefault("霓鸥");
    FCITX_ASSERT(c.selected());
    auto spans = c.learningSpans();
    FCITX_ASSERT(spans.back().chosen.input == input && spans.back().chosen.text == text);
    FCITX_ASSERT(spans.back().chosen.encodedPinyin == encoded(pinyin));
    FCITX_ASSERT(spans.back().chosen.parts.empty());
    for (size_t i = 0; i + 1 < spans.size(); ++i) {
        checkParts(spans[i].chosen);
        FCITX_ASSERT(spans[i].intent == PinyinSelectionIntent::ExplicitDefault);
    }
    FCITX_ASSERT(spans.back().intent == PinyinSelectionIntent::ExplicitAlternative);
    c.learn({false, false});
    FCITX_ASSERT(!ime.dict()->lookupWord(PinyinDictionary::UserDict, pinyin, text));
    FCITX_ASSERT(!ime.model()->history().containsBigram("纳荷", "兰泽"));
    c.learn({false, true});
    FCITX_ASSERT(ime.model()->history().containsBigram("纳荷", "兰泽"));
    FCITX_ASSERT(!ime.dict()->lookupWord(PinyinDictionary::UserDict, pinyin, text));
    std::ostringstream historyBefore, historyAfter;
    ime.model()->history().dump(historyBefore);
    c.learn({true, false});
    ime.model()->history().dump(historyAfter);
    FCITX_ASSERT(historyBefore.str() == historyAfter.str());
    FCITX_ASSERT(ime.dict()->lookupWord(PinyinDictionary::UserDict, pinyin, text));
    c.clear();

    // Reliable alternative components also preserve the whole composition preference.
    c.type("nahelanze");
    auto shown = c.candidateFeatureToCursor(candidateIndex(c, "那喝"));
    c.selectCandidatesToCursor(candidateIndex(c, "纳荷"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    shown = c.candidateFeatureToCursor(candidateIndex(c, "蓝则"));
    c.selectCandidatesToCursor(candidateIndex(c, "兰泽"),
                              PinyinSelectionIntent::ExplicitAlternative, shown);
    spans = c.learningSpans();
    FCITX_ASSERT(spans.back().chosen.text == "纳荷兰泽" &&
                 spans.back().chosen.input == "nahelanze" &&
                 spans.back().intent == PinyinSelectionIntent::ExplicitAlternative);
    c.clear();

    for (bool overLimit : {false, true}) {
        std::string raw, word, code;
        for (int i = 0; i < 8; ++i) {
            raw += "nahe";
            word += "纳荷";
            if (!code.empty()) { code += '\''; }
            code += "na'he";
        }
        if (overLimit) { raw += "na"; word += "纳"; code += "'na"; }
        c.type(raw);
        for (int i = 0; i < 8; ++i) { selectDefault("纳荷"); }
        if (overLimit) { selectDefault("纳"); }
        FCITX_ASSERT(c.selected());
        spans = c.learningSpans();
        FCITX_ASSERT(std::ranges::any_of(spans, [&](const auto &span) {
            return span.chosen.from == 0 && span.chosen.to == raw.size();
        }) == !overLimit);
        c.learn({true, false});
        FCITX_ASSERT(static_cast<bool>(ime.dict()->lookupWord(
            PinyinDictionary::UserDict, code, word)) == !overLimit);
        c.clear();
    }

    // Atom snapshots are bounded independently of the dictionary learning cap.
    // Isolate them from the phrases/history learned above. Explicit separators
    // avoid the exponentially many parse paths of a long unseparated na string.
    PinyinIME atomIme(std::make_unique<PinyinDictionary>(),
                      std::make_unique<AtomLanguageModel>());
    atomIme.dict()->addWord(PinyinDictionary::SystemDict, "na", "纳");
    atomIme.setNBest(1);
    PinyinContext atoms(&atomIme);
    for (size_t count : {35U, 36U}) {
        std::string raw, word, code;
        for (size_t i = 0; i < count; ++i) {
            if (!raw.empty()) { raw += '\''; }
            raw += "na";
            word += "纳";
            code += encoded("na");
        }
        FCITX_ASSERT(atoms.type(raw));
        auto whole = atoms.candidateFeatureToCursor(0);
        FCITX_ASSERT(whole.to == raw.size() && whole.encodedPinyin.size() == count * 2);
        FCITX_ASSERT(whole.from == 0 && whole.input == raw && whole.text == word &&
                     whole.encodedPinyin == code && whole.kind == PinyinInputKind::Full);
        if (count == 35) {
            checkParts(whole);
            FCITX_ASSERT(whole.parts.size() == 35);
        } else {
            FCITX_ASSERT(whole.parts.empty());
        }
        atoms.clear();
    }
}

} // namespace

int main() {
    PinyinIME ime(
        std::make_unique<PinyinDictionary>(),
        std::make_unique<UserLanguageModel>(LIBIME_BINARY_DIR "/data/sc.lm"));
    ime.model()->history().add({"字迹", "格子"});
    // add a manual dict
    std::stringstream ss;
    ss << "献世 xian'shi 0.0\n";
    ime.dict()->load(PinyinDictionary::SystemDict,
                     LIBIME_BINARY_DIR "/data/sc.dict",
                     PinyinDictFormat::Binary);
    ime.dict()->load(PinyinDictionary::UserDict, ss, PinyinDictFormat::Text);
    ime.dict()->addWord(1, "zi'ji'ge'zi", "自机各自");
    ime.setFuzzyFlags(PinyinFuzzyFlag::Inner);
    PinyinContext c(&ime);

    {
        c.type("xian");
        std::unordered_set<size_t> xiEndIndexes;
        for (const auto &candidate : c.candidates()) {
            if (candidate.toString() == "洗") {
                xiEndIndexes.insert(candidate.sentence().back()->to()->index());
            }
        }
        FCITX_ASSERT(xiEndIndexes.size() == 2) << xiEndIndexes.size();
        FCITX_ASSERT(c.candidateSet().count("洗") == 1);
        c.clear();
    }

    c.type("xianshi");

    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    c.select(40);
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    c.cancel();
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    c.type("shi'");
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    int i = 0;
    for (const auto &candidate : c.candidates()) {
        if (candidate.toString() == "西安市") {
            break;
        }
        i++;
    }
    c.select(i);
    FCITX_ASSERT(!c.selected());
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    c.select(0);
    FCITX_ASSERT(c.selected()) << c.sentence() << " " << c.preedit();
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    c.clear();
    FCITX_ASSERT(!c.selected());
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    c.type("zi'ji'ge'zi'");
    FCITX_ASSERT(!c.selected());
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }
    std::cout << "--------------------------------" << std::endl;
    i = 0;
    for (const auto &candidate : c.candidates()) {
        if (candidate.toString() == "子集") {
            break;
        }
        i++;
    }
    c.select(i);
    FCITX_ASSERT(!c.selected());
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    for (const auto &candidate : c.candidates()) {
        std::cout << candidate.toString() << std::endl;
    }

    std::cout << "--------------------------------" << std::endl;
    c.select(0);
    FCITX_ASSERT(c.selected()) << c.sentence() << " " << c.preedit();
    std::cout << c.sentence() << std::endl;
    std::cout << c.preedit() << std::endl;
    c.clear();
    c.type("n");
    for (const auto &candidate : c.candidates()) {
        for (const auto *node : candidate.sentence()) {
            const auto &pinyin = node->as<PinyinLatticeNode>().encodedPinyin();
            std::cout << node->word();
            if (!pinyin.empty()) {
                std::cout << " " << PinyinEncoder::decodeFullPinyin(pinyin);
            }
        }
        std::cout << std::endl;
    }

    std::cout << "--------------------------------" << std::endl;
    {
        c.clear();
        c.type("nvedai");
        std::array<size_t, 7> expectedCursor = {0, 1, 3, 4, 6, 7, 8};
        for (size_t i = 0; i <= c.size(); i++) {
            c.setCursor(i);
            size_t actualCursor =
                c.preeditWithCursor(PinyinPreeditMode::Pinyin).second;
            FCITX_ASSERT(actualCursor == expectedCursor[i])
                << "Raw Cursor: " << i << " Cursor: " << actualCursor
                << " Expected: " << expectedCursor[i];
        }
        FCITX_ASSERT(c.preedit(PinyinPreeditMode::Pinyin) == "nüe dai");
    }

    {
        c.clear();
        c.type("xi'an");
        std::array<size_t, 6> expectedCursor = {0, 1, 2, 4, 6, 7};
        for (size_t i = 0; i <= c.size(); i++) {
            c.setCursor(i);
            size_t actualCursor =
                c.preeditWithCursor(PinyinPreeditMode::RawText).second;
            FCITX_ASSERT(actualCursor == expectedCursor[i])
                << "Raw Cursor: " << i << " Cursor: " << actualCursor
                << " Expected: " << expectedCursor[i];
        }
        FCITX_ASSERT(c.preedit(PinyinPreeditMode::RawText) == "xi ' an");
    }

    {
        c.clear();
        c.type("nianglanghang");
        checkCandidatesToCursorSet(c);
        size_t i = 0;
        for (const auto &candidate : c.candidatesToCursor()) {
            if (candidate.toString() == "娘") {
                break;
            }
            i++;
        }
        FCITX_ASSERT(i < c.candidatesToCursor().size());
        c.selectCandidatesToCursor(i);
        i = c.size();
        while (i > 0) {
            --i;
            c.setCursor(i);
            checkCandidatesToCursorSet(c);
        }
    }

    {
        c.clear();
        c.type("hellonihao");
        c.selectCustom(5, "Hello");
        size_t i = 0;
        for (const auto &candidate : c.candidatesToCursor()) {
            if (candidate.toString() == "你") {
                break;
            }
            i++;
        }
        FCITX_ASSERT(i < c.candidatesToCursor().size());
        c.selectCandidatesToCursor(i);

        FCITX_ASSERT(!c.selected());
        c.selectCustom(3, "What");

        FCITX_ASSERT(c.selected());
        FCITX_ASSERT(c.selectedSentence() == "Hello你What");
    }

    {
        c.clear();
        c.type("shounihao");
        auto shouPinyin = PinyinEncoder::encodeFullPinyin("shou");
        c.selectCustom(4, "✋",
                       std::string_view(shouPinyin.data(), shouPinyin.size()));
        size_t i = 0;
        for (const auto &candidate : c.candidatesToCursor()) {
            if (candidate.toString() == "你好") {
                break;
            }
            i++;
        }
        FCITX_ASSERT(i < c.candidatesToCursor().size());
        c.selectCandidatesToCursor(i);

        FCITX_ASSERT(c.selected());
        c.learn();

        c.clear();
        c.type("shounihao");
        FCITX_ASSERT(c.candidatesToCursorSet().count("✋你好") > 0);
    }
    {
        c.clear();
        c.type("er");
        c.selectCustom(2, "");
        FCITX_ASSERT(c.selected());
        FCITX_ASSERT(c.selectedSentence() == "");
        FCITX_ASSERT(c.selectedWords().size() == 1);
        FCITX_ASSERT(c.selectedWords().front().empty());
        FCITX_ASSERT(c.selectedWordsWithPinyin().size() == 1);
    }

    // Check that context words can change prediction.
    {
        {
            c.clear();
            c.type("ta");
            size_t i = 0;
            for (const auto &candidate : c.candidatesToCursor()) {
                if (candidate.toString() == "她") {
                    break;
                }
                i++;
            }
            FCITX_ASSERT(i > 0) << i;
        }
        {
            c.clear();
            c.setContextWords({"我", "不", "知道"});
            FCITX_ASSERT(c.contextWords() ==
                         std::vector<std::string>{"不", "知道"});
            c.setContextWords({"谁", "他"});
            FCITX_ASSERT(c.contextWords() ==
                         std::vector<std::string>{"谁", "他"});
            c.appendContextWords({"爱"});
            FCITX_ASSERT(c.contextWords() ==
                         std::vector<std::string>{"他", "爱"});
            c.type("ta");
            size_t i = 0;
            for (const auto &candidate : c.candidatesToCursor()) {
                if (candidate.toString() == "她") {
                    break;
                }
                i++;
            }
            FCITX_ASSERT(i == 0) << i;
        }
    }

    {
        c.clear();
        c.clearContextWords();
        auto wordCandidateLimit = ime.wordCandidateLimit();
        ime.setWordCandidateLimit(1);
        c.type("ziran");
        checkCandidateSet(c);
        ime.setWordCandidateLimit(wordCandidateLimit);
    }

    {
        c.clear();
        c.clearContextWords();
        c.type("ziran");
        checkCandidateSet(c);
        c.clear();
        FCITX_ASSERT(!ime.model()->history().containsBigram("他", "爱"));
        c.type("taai");
        checkCandidateSet(c);
        checkCandidatesToCursorSet(c);
        size_t i = 0;
        for (const auto &candidate : c.candidatesToCursor()) {
            if (candidate.toString() == "他爱") {
                break;
            }
            i++;
        }
        FCITX_ASSERT(i < c.candidatesToCursor().size());
        c.selectCandidatesToCursor(i);

        FCITX_ASSERT(c.selected());
        FCITX_ASSERT(c.selectedSentence() == "他爱");
        c.learn();
        c.clear();
        FCITX_ASSERT(ime.model()->history().containsBigram("他", "爱"));
    }

    testRankingBaseScore();
    testCompleteSingleSyllableRanking();
    testPersonalization();
    testSelectionSourcesAndCompletedComposition();
    testDianyingComposition();
    testExplicitComposition();
    return 0;
}
