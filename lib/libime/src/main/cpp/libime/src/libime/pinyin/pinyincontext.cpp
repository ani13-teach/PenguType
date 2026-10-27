/*
 * SPDX-FileCopyrightText: 2017-2017 CSSlayer <wengxt@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "pinyincontext.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iterator>
#include <limits>
#include <list>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <boost/container_hash/hash.hpp>
#include <fcitx-utils/charutils.h>
#include <fcitx-utils/inputbuffer.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/macros.h>
#include <fcitx-utils/signals.h>
#include <fcitx-utils/stringutils.h>
#include <fcitx-utils/utf8.h>
#include "libime/core/historybigram.h"
#include "libime/core/inputbuffer.h"
#include "libime/core/languagemodel.h"
#include "libime/core/lattice.h"
#include "libime/core/segmentgraph.h"
#include "libime/core/userlanguagemodel.h"
#include "libime/pinyin/constants.h"
#include "pinyindecoder.h"
#include "pinyindecoder_p.h"
#include "pinyinencoder.h"
#include "pinyinime.h"
#include "pinyinmatchstate.h"

namespace libime {

namespace {
enum class LearnWordResult {
    Normal,  /// word is consisted all from regular word from dict.
    Custom,  /// word is consisted with custom word (e.g. symbol replacement).
    Ignored, /// not learned as word.
};

enum class SelectedPinyinType {
    Normal,
    Custom,
    Separator,
};

// Get encoded full pinyin.
std::string sentenceEncodedFullPinyin(const SentenceResult &candidate) {
    std::string pinyin;
    size_t length = 0;
    for (const auto &node : candidate.sentence()) {
        if (!node->as<PinyinLatticeNode>().encodedPinyin().empty()) {
            length += node->as<PinyinLatticeNode>().encodedPinyin().size();
        }
    }
    pinyin.reserve(length);
    for (const auto &node : candidate.sentence()) {
        if (!node->as<PinyinLatticeNode>().encodedPinyin().empty()) {
            pinyin += node->as<PinyinLatticeNode>().encodedPinyin();
        }
    }
    return pinyin;
}

size_t candidateSelectTo(const SentenceResult &candidate) {
    return candidate.sentence().empty()
               ? 0
               : candidate.sentence().back()->to()->index();
}

struct SelectedPinyin {
    SelectedPinyin(size_t s, PinyinWordNode word, SelectedPinyinType type)
        : offset_(s), word_(std::move(word)), type_(type) {}

    const std::string &encodedPinyin() const { return word_.encodedPinyin(); }

    size_t offset_;
    PinyinWordNode word_;
    SelectedPinyinType type_;
};

struct SelectionLearning {
    PinyinCandidateFeature chosen;
    PinyinCandidateFeature shownDefault;
    PinyinSelectionIntent intent = PinyinSelectionIntent::Passive;
    std::vector<PinyinLearningSpan> spans;
    PinyinSelectionSource source = PinyinSelectionSource::Automatic;
};

struct CandidateDedupByPinyin {
    std::string text_;
    std::string fullPinyin_;
    size_t selectTo_ = 0;

    bool operator==(const CandidateDedupByPinyin &other) const {
        return text_ == other.text_ && fullPinyin_ == other.fullPinyin_ &&
               selectTo_ == other.selectTo_;
    }
};

struct CandidateDedupByPinyinHash {
    size_t operator()(const CandidateDedupByPinyin &key) const {
        size_t seed = std::hash<std::string>()(key.text_);
        boost::hash_combine(seed, std::hash<std::string>()(key.fullPinyin_));
        boost::hash_combine(seed, key.selectTo_);
        return seed;
    }
};

CandidateDedupByPinyin candidateDedupByPinyin(const SentenceResult &candidate,
                                             bool keepRange = false) {
    return {.text_ = candidate.toString(),
            .fullPinyin_ = sentenceEncodedFullPinyin(candidate),
            .selectTo_ = keepRange ? candidateSelectTo(candidate) : 0};
}

struct CandidateDedupBySelectRange {
    std::string text_;
    std::string end_;

    bool operator==(const CandidateDedupBySelectRange &other) const {
        return text_ == other.text_ && end_ == other.end_;
    }
};

struct CandidateDedupBySelectRangeHash {
    size_t operator()(const CandidateDedupBySelectRange &key) const {
        size_t seed = std::hash<std::string>()(key.text_);
        boost::hash_combine(seed, std::hash<std::string>()(key.end_));
        return seed;
    }
};

CandidateDedupBySelectRange
candidateDedupBySelectRange(const SentenceResult &candidate) {
    return {.text_ = candidate.toString(),
            .end_ = std::to_string(candidateSelectTo(candidate))};
}

bool hasCorrection(const SentenceResult &candidate) {
    return std::ranges::any_of(
        candidate.sentence(), [](const LatticeNode *node) {
            return node->as<PinyinLatticeNode>().isCorrection();
        });
}

} // namespace

class PinyinContextPrivate : public fcitx::QPtrHolder<PinyinContext> {
public:
    PinyinContextPrivate(PinyinContext *q, PinyinIME *ime)
        : QPtrHolder(q), ime_(ime), matchState_(q) {}

    std::vector<std::vector<SelectedPinyin>> selected_;
    std::vector<SelectionLearning> selectionLearning_;
    PinyinCandidateScoreProvider scoreProvider_;
    std::vector<PinyinCandidateFeature> candidateFeatures_;
    mutable std::vector<PinyinCandidateFeature> candidatesToCursorFeatures_;

    bool sp_ = false;
    int maxSentenceLength_ = -1;
    PinyinIME *ime_;
    SegmentGraph segs_;
    Lattice lattice_;
    PinyinMatchState matchState_;
    std::vector<SentenceResult> candidates_;
    std::unordered_set<std::string> candidatesSet_;
    mutable bool candidatesToCursorNeedUpdate_ = true;
    mutable std::vector<SentenceResult> candidatesToCursor_;
    mutable std::unordered_set<std::string> candidatesToCursorSet_;
    std::vector<fcitx::ScopedConnection> conn_;
    std::list<PinyinWordNode> contextWords_;

    std::string normalizedInput(size_t from, size_t to) const {
        FCITX_Q();
        auto input = q->userInput().substr(from, to - from);
        for (auto &ch : input) {
            ch = fcitx::charutils::tolower(ch);
        }
        return input;
    }

    PinyinInputKind segmentKind(std::string_view raw, bool correction) const {
        if (correction) {
            return PinyinInputKind::Correction;
        }
        std::string lower(raw);
        for (auto &ch : lower) {
            ch = fcitx::charutils::tolower(ch);
        }
        auto spProfile = matchState_.shuangpinProfile();
        auto syllables = spProfile
            ? PinyinEncoder::shuangpinToSyllables(
                  lower, *spProfile, PinyinFuzzyFlag::None)
            : PinyinEncoder::stringToSyllables(lower, PinyinFuzzyFlag::None);
        bool complete = std::ranges::any_of(syllables, [](const auto &s) {
            return std::ranges::any_of(s.second, [](const auto &f) {
                return f.first != PinyinFinal::Invalid;
            });
        });
        return complete ? PinyinInputKind::Full : PinyinInputKind::Abbreviated;
    }

    static PinyinInputKind combineKind(PinyinInputKind a, PinyinInputKind b) {
        if (a == PinyinInputKind::Correction || b == PinyinInputKind::Correction) {
            return PinyinInputKind::Correction;
        }
        return a == b ? a : PinyinInputKind::Mixed;
    }

    PinyinInputKind inputKind(const SentenceResult &candidate) const {
        if (hasCorrection(candidate)) {
            return PinyinInputKind::Correction;
        }
        bool full = false, abbreviated = false;
        for (const auto *node : candidate.sentence()) {
            const auto &path = node->path();
            for (size_t i = 1; i < path.size(); ++i) {
                auto raw = segs_.segment(path[i - 1]->index(), path[i]->index());
                if (raw.empty() || raw.front() == '\'') {
                    continue;
                }
                bool complete = segmentKind(raw, false) == PinyinInputKind::Full;
                full = full || complete;
                abbreviated = abbreviated || !complete;
            }
        }
        return full && abbreviated ? PinyinInputKind::Mixed
             : abbreviated ? PinyinInputKind::Abbreviated : PinyinInputKind::Full;
    }

    // Replay the actual sentence, not node.state()/prev(): an n-best sentence
    // may reach a shared lattice node through a different, non-best parent.
    float rankingBaseScore(const SentenceResult &candidate) const {
        FCITX_Q();
        const auto *model = ime_->model();
        State state = q->state();
        float score = 0;
        for (const auto *node : candidate.sentence()) {
            State next;
            score += model->score(state, *node, next);
            score += node->cost();
            state = std::move(next);
        }
        if (!candidate.sentence().empty()) {
            const auto *end = candidate.sentence().back()->to();
            if (end == &segs_.end()) {
                // Match Decoder's end node, including its empty word. Every
                // full-input path uses EOS, even a dictionary/lattice result.
                WordNode eos("", model->endSentence());
                State next;
                score += model->score(state, eos, next);
            } else {
                // Cursor prefixes are still partial input, even if they fill
                // the cursor range. Keep the enumeration's distance penalty.
                score += static_cast<float>(segs_.distanceToEnd(*end)) *
                         (model->unknownPenalty() / PINYIN_DISTANCE_PENALTY_FACTOR);
            }
        }
        return score;
    }

    PinyinCandidateFeature feature(const SentenceResult &candidate,
                                   size_t order) const {
        FCITX_Q();
        PinyinCandidateFeature result;
        result.from = q->selectedLength();
        result.to = result.from + candidateSelectTo(candidate);
        result.input = normalizedInput(result.from, result.to);
        result.text = candidate.toString();
        result.encodedPinyin = sentenceEncodedFullPinyin(candidate);
        result.kind = inputKind(candidate);
        result.baseScore = rankingBaseScore(candidate);
        result.originalOrder = order;
        result.parts = syllableFeatures(candidate, result);
        return result;
    }

    // Keep scores and lattice nodes intact: ranking is an index permutation.
    // The first group must consume the whole requested range. Partial candidates
    // are grouped by their exact endpoint, longest first; scores never cross it.
    void rankCandidates(std::vector<SentenceResult> &candidates,
                        std::vector<PinyinCandidateFeature> &features,
                        size_t completeTo) const {
        if (features.empty()) {
            features.reserve(candidates.size());
            for (size_t i = 0; i < candidates.size(); ++i) {
                features.push_back(feature(candidates[i], i));
            }
        }
        FCITX_Q();
        // A complete single syllable wins over an implicit internal split (lin
        // versus li+n). Internal separators, multi-syllable input and shuangpin
        // keep their existing ranking policy. A leading separator may remain
        // after selecting a prefix; it does not split the remaining syllable.
        const auto raw = normalizedInput(q->selectedLength(), completeTo);
        const auto first = raw.find_first_not_of('\'');
        const bool preferSingleSyllable =
            !sp_ && first != std::string::npos &&
            segmentKind(std::string_view(raw).substr(first), false) ==
                PinyinInputKind::Full;
        if (!scoreProvider_ && !preferSingleSyllable) {
            return;
        }
        auto isSingleSyllable = [&](size_t index) {
            const auto &f = features[index];
            return preferSingleSyllable && f.to == completeTo &&
                   f.kind == PinyinInputKind::Full && f.encodedPinyin.size() == 2;
        };
        for (size_t i = 0; i < features.size(); ++i) {
            features[i].spellingTier = preferSingleSyllable && !isSingleSyllable(i) ? 1 : 0;
        }
        std::vector<std::pair<size_t, double>> order;
        order.reserve(candidates.size());
        std::unordered_set<size_t> boostedRanges;
        for (size_t i = 0; i < candidates.size(); ++i) {
            auto bonus = scoreProvider_ ? scoreProvider_(features[i]) : 0.0F;
            if (!std::isfinite(bonus)) {
                bonus = 0;
            }
            constexpr float maxBonus = 16.0F;
            bonus = std::clamp(bonus, -maxBonus, maxBonus);
            if (bonus != 0) {
                boostedRanges.insert(features[i].to);
            }
            const double base = std::isfinite(features[i].baseScore)
                ? features[i].baseScore : -std::numeric_limits<double>::max();
            order.emplace_back(i, base + bonus);
        }
        std::stable_sort(order.begin(), order.end(), [&](const auto &a, const auto &b) {
            const auto aTo = features[a.first].to;
            const auto bTo = features[b.first].to;
            if ((aTo == completeTo) != (bTo == completeTo)) {
                return aTo == completeTo;
            }
            if (aTo != bTo) {
                return aTo > bTo;
            }
            if (isSingleSyllable(a.first) != isSingleSyllable(b.first)) {
                return isSingleSyllable(a.first);
            }
            // Within the same spelling tier, a zero provider preserves decoder
            // order. Nonzero bonuses compare only normalized path scores.
            return boostedRanges.contains(aTo) && a.second > b.second;
        });
        auto oldCandidates = std::move(candidates);
        auto oldFeatures = std::move(features);
        candidates.clear();
        features.clear();
        candidates.reserve(order.size());
        features.reserve(order.size());
        for (const auto &item : order) {
            const auto index = item.first;
            candidates.push_back(std::move(oldCandidates[index]));
            features.push_back(std::move(oldFeatures[index]));
        }
    }

    // Only a one-character/one-syllable mapping with the real lattice path
    // supplies reliable correction evidence. No pronunciation is guessed.
    std::vector<PinyinCandidateFeature>
    syllableFeatures(const SentenceResult &candidate,
                     const PinyinCandidateFeature &whole) const {
        std::vector<PinyinCandidateFeature> result;
        constexpr size_t maxParts = 35;
        if (whole.encodedPinyin.empty() || whole.encodedPinyin.size() > maxParts * 2) {
            return {};
        }
        result.reserve(whole.encodedPinyin.size() / 2);
        size_t from = whole.from;
        for (const auto *node : candidate.sentence()) {
            const auto &code = node->as<PinyinLatticeNode>().encodedPinyin();
            if (whole.from + node->from()->index() != from ||
                code.empty() || code.size() % 2 ||
                fcitx::utf8::length(node->word()) != code.size() / 2) {
                return {};
            }
            auto character = fcitx::utf8::MakeUTF8CharIterator(
                node->word().begin(), node->word().end());
            size_t syllable = 0;
            const auto &path = node->path();
            for (size_t i = 1; i < path.size(); ++i) {
                auto raw = segs_.segment(path[i - 1]->index(), path[i]->index());
                if (raw.empty()) {
                    continue;
                }
                if (raw.front() == '\'') {
                    if (!std::ranges::all_of(raw, [](char ch) { return ch == '\''; })) {
                        return {};
                    }
                    // Give separators to the preceding atom consistently, even
                    // when two different dictionary words share this path.
                    if (!result.empty()) {
                        result.back().to = whole.from + path[i]->index();
                        result.back().input = normalizedInput(result.back().from, result.back().to);
                        from = result.back().to;
                    }
                    continue;
                }
                if (syllable * 2 >= code.size()) {
                    return {};
                }
                PinyinCandidateFeature part;
                part.baseScore = whole.baseScore;
                part.originalOrder = whole.originalOrder;
                part.from = from;
                part.to = whole.from + path[i]->index();
                if (part.to <= part.from || part.to > whole.to || result.size() >= maxParts) {
                    return {};
                }
                part.input = normalizedInput(part.from, part.to);
                part.text = std::string(character.view());
                part.encodedPinyin = code.substr(syllable * 2, 2);
                part.kind = segmentKind(raw, node->as<PinyinLatticeNode>().isCorrection());
                result.push_back(std::move(part));
                from = result.back().to;
                ++syllable;
                ++character;
            }
            if (syllable == 0 || syllable * 2 != code.size() ||
                whole.from + node->to()->index() > whole.to) {
                return {};
            }
            // Include a trailing separator in the consumed range.
            result.back().to = whole.from + node->to()->index();
            result.back().input = normalizedInput(result.back().from, result.back().to);
            from = result.back().to;
        }
        if (from != whole.to) {
            return {};
        }
        return result;
    }

    SelectionLearning selectionEvidence(PinyinCandidateFeature chosen,
                                       PinyinSelectionIntent intent,
                                       const PinyinCandidateFeature &shownDefault,
                                       PinyinSelectionSource source = PinyinSelectionSource::Automatic) const {
        SelectionLearning result{std::move(chosen), shownDefault, intent, {}, source};
        if (intent != PinyinSelectionIntent::ExplicitAlternative) {
            result.spans.push_back({result.chosen, intent});
            return result;
        }
        const PinyinCandidateFeature *defaultFeature = nullptr;
        auto findDefault = [&](const auto &features) {
            for (size_t i = 0; i < features.size(); ++i) {
                const auto &f = features[i];
                if (f.from == shownDefault.from && f.to == shownDefault.to &&
                    f.input == shownDefault.input && f.text == shownDefault.text &&
                    f.encodedPinyin == shownDefault.encodedPinyin) {
                    defaultFeature = &f;
                    break;
                }
            }
        };
        findDefault(candidateFeatures_);
        if (!defaultFeature) {
            findDefault(candidatesToCursorFeatures_);
        }
        if (result.chosen.parts.empty() || !defaultFeature || defaultFeature->parts.empty()) {
            result.spans.push_back({result.chosen, PinyinSelectionIntent::Passive});
            return result;
        }
        const auto &defaultParts = defaultFeature->parts;
        for (const auto &part : result.chosen.parts) {
            auto matched = std::find_if(defaultParts.begin(), defaultParts.end(),
                                       [&part](const auto &ref) {
                return part.from == ref.from && part.to == ref.to;
            });
            auto signal = PinyinSelectionIntent::Passive;
            if (matched != defaultParts.end()) {
                signal = part.text == matched->text &&
                         part.encodedPinyin == matched->encodedPinyin
                    ? PinyinSelectionIntent::ExplicitDefault
                    : PinyinSelectionIntent::ExplicitAlternative;
            }
            if (!result.spans.empty() && result.spans.back().intent == signal &&
                result.spans.back().chosen.to == part.from) {
                auto &previous = result.spans.back().chosen;
                previous.to = part.to;
                previous.input += part.input;
                previous.text += part.text;
                previous.encodedPinyin += part.encodedPinyin;
                previous.kind = combineKind(previous.kind, part.kind);
                previous.parts.push_back(part);
            } else {
                auto span = part;
                span.parts.push_back(part);
                result.spans.push_back({std::move(span), signal});
            }
        }
        return result;
    }

    bool explicitComposition() const {
        return selectionLearning_.size() > 1 &&
            std::ranges::all_of(selectionLearning_, [](const auto &selection) {
                return selection.intent != PinyinSelectionIntent::Passive &&
                       !selection.chosen.encodedPinyin.empty();
            });
    }

    size_t alignCursorToNextSegment() const {
        FCITX_Q();
        auto currentCursor = q->cursor();
        auto start = q->selectedLength();
        if (currentCursor < start) {
            return start;
        }
        while (segs_.nodes(currentCursor - start).empty() &&
               currentCursor < q->size()) {
            currentCursor += 1;
        }
        return currentCursor;
    }

    bool needCandidatesToCursor() const {
        FCITX_Q();
        if (q->cursor() == q->selectedLength()) {
            return false;
        }

        return alignCursorToNextSegment() != q->size();
    }

    void clearCandidates() {
        candidates_.clear();
        candidateFeatures_.clear();
        candidatesToCursor_.clear();
        candidatesToCursorFeatures_.clear();
        candidatesToCursorNeedUpdate_ = false;
        candidatesSet_.clear();
        candidatesToCursorSet_.clear();
    }

    void updateCandidatesToCursor() const {
        FCITX_Q();
        if (!candidatesToCursorNeedUpdate_) {
            return;
        }
        candidatesToCursorNeedUpdate_ = false;
        candidatesToCursor_.clear();
        candidatesToCursorFeatures_.clear();
        candidatesToCursorSet_.clear();

        auto append = [this](SentenceResult candidate, size_t originalOrder) {
            candidatesToCursorFeatures_.push_back(feature(candidate, originalOrder));
            candidatesToCursor_.push_back(std::move(candidate));
        };
        auto start = q->selectedLength();
        auto currentCursor = alignCursorToNextSegment();
        // The lattice prefix participates in the same ranking as every candidate.
        auto nodeRange = lattice_.nodes(&segs_.node(currentCursor - start));
        if (!nodeRange.empty()) {
            append(nodeRange.front().toSentenceResult(), candidates_.size());
        }
        for (size_t i = 0; i < candidates_.size(); ++i) {
            const auto &candidate = candidates_[i];
            const auto &sentence = candidate.sentence();
            if (sentence.size() == 1) {
                if (candidateSelectTo(candidate) + start > currentCursor) {
                    continue;
                }
                append(candidate, candidateFeatures_[i].originalOrder);
            } else if (sentence.size() > 1) {
                auto newSentence = sentence;
                while (!newSentence.empty() &&
                       newSentence.back()->to()->index() + start > currentCursor) {
                    newSentence.pop_back();
                }
                if (!newSentence.empty()) {
                    SentenceResult partial(newSentence, newSentence.back()->score());
                    append(std::move(partial), candidateFeatures_[i].originalOrder);
                }
            }
        }
        rankCandidates(candidatesToCursor_, candidatesToCursorFeatures_, currentCursor);
        auto raw = std::move(candidatesToCursor_);
        auto features = std::move(candidatesToCursorFeatures_);
        candidatesToCursor_.clear();
        candidatesToCursorFeatures_.clear();
        std::unordered_map<CandidateDedupByPinyin, size_t, CandidateDedupByPinyinHash>
            duplicateByPinyin;
        for (size_t i = 0; i < raw.size(); ++i) {
            auto key = candidateDedupByPinyin(raw[i], bool(scoreProvider_));
            auto [iter, inserted] = duplicateByPinyin.emplace(
                std::move(key), candidatesToCursor_.size());
            if (!inserted) {
                auto old = iter->second;
                // Preserve legacy longest-prefix deduplication without a provider.
                if (!scoreProvider_ &&
                    std::make_tuple(candidateSelectTo(raw[i]), raw[i].score()) >
                    std::make_tuple(candidateSelectTo(candidatesToCursor_[old]),
                                    candidatesToCursor_[old].score())) {
                    candidatesToCursor_[old] = std::move(raw[i]);
                    candidatesToCursorFeatures_[old] = std::move(features[i]);
                }
                continue;
            }
            candidatesToCursor_.push_back(std::move(raw[i]));
            candidatesToCursorFeatures_.push_back(std::move(features[i]));
        }
        std::unordered_set<CandidateDedupBySelectRange, CandidateDedupBySelectRangeHash>
            duplicateByRange;
        auto keptFeatures = std::move(candidatesToCursorFeatures_);
        candidatesToCursorFeatures_.clear();
        size_t index = 0;
        std::erase_if(candidatesToCursor_, [&](const SentenceResult &candidate) {
            auto current = index++;
            if (!duplicateByRange.insert(candidateDedupBySelectRange(candidate)).second &&
                !scoreProvider_ && hasCorrection(candidate)) {
                return true;
            }
            candidatesToCursorFeatures_.push_back(std::move(keptFeatures[current]));
            candidatesToCursorSet_.insert(candidate.toString());
            return false;
        });
    }

    template <typename FillSentence>
    void selectHelper(const FillSentence &fillSentence,
                      SelectionLearning learning) {
        FCITX_Q();
        selected_.emplace_back();
        selectionLearning_.push_back(std::move(learning));

        auto &selection = selected_.back();
        fillSentence(selection);
        // add some special code for handling separator at the end
        auto remain =
            std::string_view(q->userInput()).substr(q->selectedLength());
        if (!remain.empty()) {
            if (std::all_of(remain.begin(), remain.end(),
                            [](char c) { return c == '\''; })) {
                selection.emplace_back(q->size(), PinyinWordNode({}, 0),
                                       SelectedPinyinType::Separator);
            }
        }

        q->update();
    }

    void select(const SentenceResult &sentence, SelectionLearning learning) {
        FCITX_Q();
        auto offset = q->selectedLength();
        selectHelper([offset, &sentence,
                      this](std::vector<SelectedPinyin> &selection) {
            for (const auto &p : sentence.sentence()) {
                selection.emplace_back(
                    offset + p->to()->index(),
                    PinyinWordNode{
                        {p->word(), p->as<PinyinLatticeNode>().encodedPinyin()},
                        ime_->model()->index(p->word())},

                    SelectedPinyinType::Normal);
            }
        }, std::move(learning));
    }

    void selectCustom(size_t inputLength, std::string_view segment,
                      std::string_view encodedPinyin, SelectionLearning learning) {
        FCITX_Q();
        auto offset = q->selectedLength();
        selectHelper([this, offset, &segment, inputLength,
                      &encodedPinyin](std::vector<SelectedPinyin> &selection) {
            auto index = ime_->model()->index(segment);
            selection.emplace_back(
                offset + inputLength,
                PinyinWordNode{{segment, encodedPinyin}, index},
                SelectedPinyinType::Custom);
        }, std::move(learning));
    }

    std::tuple<LearnWordResult, std::string> learnWord() {
        std::string ss;
        std::string pinyin;
        if (selected_.empty()) {
            return {LearnWordResult::Ignored, ""};
        }
        // don't learn existing word.
        if (selected_.size() == 1 && selected_[0].size() == 1) {
            return {LearnWordResult::Ignored, ""};
        }
        // Validate the learning word.
        // All single || custom || length <= 4
        bool hasCustom = false;
        size_t totalPinyinLength = 0;
        bool isAllSingleWord = true;
        for (auto &s : selected_) {
            isAllSingleWord =
                isAllSingleWord &&
                (s.empty() || (s.size() == 1 &&
                               (s[0].type_ == SelectedPinyinType::Separator ||
                                s[0].encodedPinyin().size() == 2)));
            for (auto &item : s) {
                if (item.type_ == SelectedPinyinType::Separator) {
                    continue;
                }
                if (item.type_ == SelectedPinyinType::Custom) {
                    hasCustom = true;
                }
                // We can't learn non pinyin word.
                if (item.encodedPinyin().empty() ||
                    item.encodedPinyin().size() % 2 != 0) {
                    return {LearnWordResult::Ignored, ""};
                }
                totalPinyinLength += item.encodedPinyin().size() / 2;
            }
        }

        FCITX_Q();
        if (totalPinyinLength > 16) {
            return {LearnWordResult::Ignored, ""};
        }
        if (!hasCustom) {
            if (!isAllSingleWord && totalPinyinLength > 4 &&
                !explicitComposition()) {
                return {LearnWordResult::Ignored, ""};
            }
            if (!explicitComposition() &&
                ime_->model()->containsNonUnigram(q->selectedWords())) {
                return {LearnWordResult::Ignored, ""};
            }
        }

        for (auto &s : selected_) {
            for (auto &item : s) {
                if (item.type_ == SelectedPinyinType::Separator) {
                    continue;
                }
                assert(!item.encodedPinyin().empty());
                assert(item.encodedPinyin().size() % 2 == 0);
                ss += item.word_.word();
                if (!pinyin.empty()) {
                    pinyin.push_back('\'');
                }
                pinyin += PinyinEncoder::decodeFullPinyin(item.encodedPinyin());
            }
        }

        if (auto opt = ime_->dict()->lookupWord(PinyinDictionary::UserDict,
                                                pinyin, ss)) {
            return {LearnWordResult::Ignored, ""};
        }

        ime_->dict()->addWord(PinyinDictionary::UserDict, pinyin, ss,
                              hasCustom ? -1 : 0);

        auto encodedPinyin = PinyinEncoder::encodeFullPinyinWithFlags(
            pinyin, PinyinFuzzyFlag::VE_UE);

        return {hasCustom ? LearnWordResult::Custom : LearnWordResult::Normal,
                std::string(encodedPinyin.data(), encodedPinyin.size())};
    }
};

void matchPinyinCase(std::string_view ref, std::string &actualPinyin) {
    if (ref.size() != fcitx::utf8::length(actualPinyin)) {
        return;
    }

    auto iter = fcitx::utf8::MakeUTF8CharIterator(actualPinyin.begin(),
                                                  actualPinyin.end());
    for (size_t i = 0; i < ref.size(); ++i, ++iter) {
        if (fcitx::charutils::isupper(ref[i])) {
            auto charRange = iter.charRange();
            if (iter.charLength() == 1 &&
                fcitx::charutils::islower(iter.view()[0])) {
                *charRange.first = fcitx::charutils::toupper(*charRange.first);
            } else if (*iter == 0x00fc) {
                *charRange.first = 0xc3;
                *std::next(charRange.first) = 0x9c;
            }
        }
    }
}

PinyinContext::PinyinContext(PinyinIME *ime)
    : InputBuffer(fcitx::InputBufferOption::AsciiOnly),
      d_ptr(std::make_unique<PinyinContextPrivate>(this, ime)) {
    FCITX_D();
    d->conn_.emplace_back(
        ime->connect<PinyinIME::optionChanged>([this]() { clear(); }));
    d->conn_.emplace_back(
        ime->dict()->connect<PinyinDictionary::dictionaryChanged>(
            [this](size_t) {
                FCITX_D();
                d->matchState_.clear();
            }));
}

PinyinContext::~PinyinContext() {}

void PinyinContext::setUseShuangpin(bool sp) {
    FCITX_D();
    d->sp_ = sp;
    d->matchState_.clear();
}

bool PinyinContext::useShuangpin() const {
    FCITX_D();
    return d->sp_;
}

void PinyinContext::setMaxSentenceLength(int length) {
    FCITX_D();
    d->maxSentenceLength_ = length;
    d->matchState_.clear();
}

int PinyinContext::maxSentenceLength() const {
    FCITX_D();
    return d->maxSentenceLength_;
}

bool PinyinContext::typeImpl(const char *s, size_t length) {
    FCITX_D();
    if (d->maxSentenceLength_ > 0 && !d->candidates_.empty()) {
        auto size = 0;
        for (const auto &s : d->candidates_[0].sentence()) {
            // This is pinyin length + 1
            auto segLength = s->path().size();
            size +=
                std::max(static_cast<decltype(segLength)>(1), segLength) - 1;
        }
        if (size > d->maxSentenceLength_) {
            return false;
        }
    }
    auto changed = cancelTill(cursor());
    changed = InputBuffer::typeImpl(s, length) || changed;
    if (changed) {
        update();
    }
    return changed;
}

void PinyinContext::erase(size_t from, size_t to) {
    if (from == to) {
        return;
    }

    // check if erase everything
    if (from == 0 && to >= size()) {
        FCITX_D();
        d->clearCandidates();
        d->selected_.clear();
        d->selectionLearning_.clear();
        d->lattice_.clear();
        d->matchState_.clear();
        d->segs_ = SegmentGraph();
    } else {
        cancelTill(from);
    }
    InputBuffer::erase(from, to);

    if (!empty()) {
        update();
    }
}

void PinyinContext::setCursor(size_t pos) {
    FCITX_D();
    auto oldCursor = cursor();
    auto cancelled = cancelTill(pos);
    InputBuffer::setCursor(pos);
    if (cancelled) {
        update();
    } else {
        if (cursor() != oldCursor) {
            d->candidatesToCursorNeedUpdate_ = true;
        }
    }
}

int PinyinContext::pinyinBeforeCursor() const {
    FCITX_D();
    auto len = selectedLength();
    auto c = cursor();
    if (c < len) {
        return -1;
    }
    c -= len;
    if (!d->candidates_.empty()) {
        for (const auto &s : d->candidates_[0].sentence()) {
            for (auto iter = s->path().begin(),
                      end = std::prev(s->path().end());
                 iter < end; iter++) {
                auto from = (*iter)->index();
                auto to = (*std::next(iter))->index();
                if (to >= c) {
                    return from + len;
                }
            }
        }
    }
    return -1;
}

int PinyinContext::pinyinAfterCursor() const {
    FCITX_D();
    auto len = selectedLength();
    auto c = cursor();
    if (c < len) {
        return -1;
    }
    c -= len;
    if (!d->candidates_.empty()) {
        for (const auto &s : d->candidates_[0].sentence()) {
            for (auto iter = s->path().begin(),
                      end = std::prev(s->path().end());
                 iter < end; iter++) {
                auto to = (*std::next(iter))->index();
                if (to > c) {
                    return to + len;
                }
            }
        }
    }
    return -1;
}

const std::vector<SentenceResult> &PinyinContext::candidates() const {
    FCITX_D();
    return d->candidates_;
}

const std::unordered_set<std::string> &PinyinContext::candidateSet() const {
    FCITX_D();
    return d->candidatesSet_;
}

const std::vector<SentenceResult> &PinyinContext::candidatesToCursor() const {
    FCITX_D();
    if (!d->needCandidatesToCursor()) {
        return d->candidates_;
    }
    d->updateCandidatesToCursor();
    return d->candidatesToCursor_;
}

const std::unordered_set<std::string> &
PinyinContext::candidatesToCursorSet() const {
    FCITX_D();
    if (!d->needCandidatesToCursor()) {
        return d->candidatesSet_;
    }
    d->updateCandidatesToCursor();
    return d->candidatesToCursorSet_;
}

void PinyinContext::select(size_t idx) {
    FCITX_D();
    const auto &candidates = this->candidates();
    assert(idx < candidates.size());
    const auto chosen = d->candidateFeatures_.at(idx);
    d->select(candidates[idx], d->selectionEvidence(
        chosen, PinyinSelectionIntent::Passive, {}));
}

void PinyinContext::selectCandidatesToCursor(size_t idx) {
    selectCandidatesToCursor(idx, PinyinSelectionIntent::Passive, {});
}

void PinyinContext::setCandidateScoreProvider(PinyinCandidateScoreProvider provider) {
    FCITX_D();
    d->scoreProvider_ = std::move(provider);
    if (!empty()) {
        update();
    }
}

PinyinCandidateFeature PinyinContext::candidateFeatureToCursor(size_t idx) const {
    FCITX_D();
    candidatesToCursor();
    return d->needCandidatesToCursor()
        ? d->candidatesToCursorFeatures_.at(idx) : d->candidateFeatures_.at(idx);
}

void PinyinContext::selectCandidatesToCursor(
    size_t idx, PinyinSelectionIntent intent,
    const PinyinCandidateFeature &shownDefault, PinyinSelectionSource source) {
    FCITX_D();
    const auto &candidates = this->candidatesToCursor();
    assert(idx < candidates.size());
    auto learning = d->selectionEvidence(
        candidateFeatureToCursor(idx), intent, shownDefault, source);
    d->select(candidates[idx], std::move(learning));
}

void PinyinContext::selectCustom(size_t inputLength, std::string_view segment,
                               std::string_view encodedPinyin) {
    selectCustom(inputLength, segment, encodedPinyin,
                 PinyinSelectionIntent::Passive, {});
}

void PinyinContext::selectCustom(size_t inputLength, std::string_view segment,
                               std::string_view encodedPinyin,
                               PinyinSelectionIntent intent,
                               const PinyinCandidateFeature &shownDefault,
                               PinyinSelectionSource source) {
    FCITX_D();
    if (inputLength == 0 || inputLength > size() - selectedLength()) {
        throw std::out_of_range("Invalid input length");
    }
    if (encodedPinyin.size() % 2 != 0) {
        throw std::invalid_argument("Invalid encoded pinyin");
    }
    PinyinCandidateFeature chosen;
    chosen.from = selectedLength();
    chosen.to = chosen.from + inputLength;
    chosen.input = d->normalizedInput(chosen.from, chosen.to);
    chosen.text = std::string(segment);
    chosen.encodedPinyin = std::string(encodedPinyin);
    // Only a matching real candidate can supply phonetic/range evidence.
    const auto &candidates = candidatesToCursor();
    for (size_t i = 0; i < candidates.size(); ++i) {
        auto candidate = candidateFeatureToCursor(i);
        if (candidate.from == chosen.from && candidate.to == chosen.to) {
            chosen.kind = candidate.kind;
        }
        if (candidate.from == chosen.from && candidate.to == chosen.to &&
            candidate.text == chosen.text &&
            candidate.encodedPinyin == chosen.encodedPinyin &&
            !chosen.encodedPinyin.empty()) {
            auto learning = d->selectionEvidence(candidate, intent, shownDefault, source);
            d->selectCustom(inputLength, segment, encodedPinyin, std::move(learning));
            return;
        }
    }
    SelectionLearning learning{chosen, shownDefault, intent,
        {{chosen, intent == PinyinSelectionIntent::ExplicitDefault
                      ? intent : PinyinSelectionIntent::Passive}}, source};
    d->selectCustom(inputLength, segment, encodedPinyin, std::move(learning));
}

std::vector<PinyinSelectionSnapshot> PinyinContext::selectionSnapshots() const {
    FCITX_D();
    std::vector<PinyinSelectionSnapshot> result;
    result.reserve(d->selectionLearning_.size());
    for (const auto &selection : d->selectionLearning_) {
        result.push_back({selection.chosen, selection.shownDefault, selection.intent,
                          selection.source});
    }
    return result;
}

std::optional<PinyinCandidateFeature> PinyinContext::completedComposition() const {
    FCITX_D();
    if (!selected() || d->selectionLearning_.size() < 2 ||
        d->selectionLearning_.size() != d->selected_.size()) {
        return std::nullopt;
    }
    PinyinCandidateFeature whole;
    bool direct = false;
    for (const auto &selection : d->selectionLearning_) {
        const auto &chosen = selection.chosen;
        if (selection.source == PinyinSelectionSource::Automatic ||
            chosen.from != whole.to || chosen.to <= chosen.from ||
            chosen.to > size() || chosen.kind == PinyinInputKind::Correction ||
            chosen.input != d->normalizedInput(chosen.from, chosen.to) ||
            chosen.parts.empty()) {
            return std::nullopt;
        }
        // Parts only prove the reading of this real selection; their number
        // must never be interpreted as a count of active selections.
        size_t end = chosen.from;
        std::string text, pinyin, input;
        for (const auto &part : chosen.parts) {
            if (part.from != end || part.to <= part.from || part.to > chosen.to ||
                part.kind == PinyinInputKind::Correction ||
                part.encodedPinyin.size() != 2 || part.text.empty() ||
                !fcitx::utf8::validate(part.text) ||
                fcitx::utf8::length(part.text) != 1 ||
                part.input != d->normalizedInput(part.from, part.to) ||
                !PinyinEncoder::isValidInitial(part.encodedPinyin[0]) ||
                !PinyinEncoder::isValidFinal(part.encodedPinyin[1]) ||
                !PinyinEncoder::isValidInitialFinal(
                    static_cast<PinyinInitial>(part.encodedPinyin[0]),
                    static_cast<PinyinFinal>(part.encodedPinyin[1]))) {
                return std::nullopt;
            }
            const auto ch = fcitx::utf8::getChar(part.text);
            const bool han =
                ch == 0x3007 || (ch >= 0x3400 && ch <= 0x4dbf) ||
                (ch >= 0x4e00 && ch <= 0x9fff) ||
                (ch >= 0xf900 && ch <= 0xfaff) ||
                (ch >= 0x20000 && ch <= 0x2a6df) ||
                (ch >= 0x2a700 && ch <= 0x2b73f) ||
                (ch >= 0x2b740 && ch <= 0x2b81f) ||
                (ch >= 0x2b820 && ch <= 0x2ceaf) ||
                (ch >= 0x2ceb0 && ch <= 0x2ebef) ||
                (ch >= 0x2ebf0 && ch <= 0x2ee5f) ||
                (ch >= 0x2f800 && ch <= 0x2fa1f) ||
                (ch >= 0x30000 && ch <= 0x3134f) ||
                (ch >= 0x31350 && ch <= 0x323af);
            if (!han) {
                return std::nullopt;
            }
            end = part.to;
            input += part.input;
            text += part.text;
            pinyin += part.encodedPinyin;
        }
        if (end != chosen.to || input != chosen.input || text != chosen.text ||
            pinyin != chosen.encodedPinyin) {
            return std::nullopt;
        }
        direct = direct || selection.source == PinyinSelectionSource::DirectSelection;
        whole.kind = whole.to == 0 ? chosen.kind
                                  : d->combineKind(whole.kind, chosen.kind);
        whole.to = chosen.to;
        whole.input += chosen.input;
        whole.text += chosen.text;
        whole.encodedPinyin += chosen.encodedPinyin;
        if (whole.encodedPinyin.size() > 32) {
            return std::nullopt;
        }
    }
    if (!direct || whole.to != size() || whole.input != d->normalizedInput(0, size()) ||
        whole.text != selectedSentence() || whole.encodedPinyin.size() < 4) {
        return std::nullopt;
    }
    return whole;
}

std::vector<PinyinLearningSpan> PinyinContext::learningSpans() const {
    FCITX_D();
    std::vector<PinyinLearningSpan> spans;
    for (const auto &selection : d->selectionLearning_) {
        spans.insert(spans.end(), selection.spans.begin(), selection.spans.end());
    }
    if (selected() && d->explicitComposition()) {
        auto whole = d->selectionLearning_.front().chosen;
        whole.to = selectedLength();
        whole.input = d->normalizedInput(whole.from, whole.to);
        whole.text = selectedSentence();
        whole.encodedPinyin.clear();
        // A composed snapshot has no single lattice path. Keep its atom list
        // empty rather than accidentally retaining the first selection's parts.
        whole.parts.clear();
        // Completing several reliable explicit selections expresses a preference
        // for the whole composition, even when individual atoms are defaults.
        bool reliableEvidence = true;
        bool full = false, abbreviated = false, correction = false;
        for (const auto &selection : d->selectionLearning_) {
            whole.encodedPinyin += selection.chosen.encodedPinyin;
            full = full || selection.chosen.kind == PinyinInputKind::Full ||
                   selection.chosen.kind == PinyinInputKind::Mixed;
            abbreviated = abbreviated || selection.chosen.kind == PinyinInputKind::Abbreviated ||
                          selection.chosen.kind == PinyinInputKind::Mixed;
            correction = correction || selection.chosen.kind == PinyinInputKind::Correction;
            reliableEvidence = reliableEvidence && !selection.chosen.parts.empty() &&
                !selection.spans.empty() &&
                std::ranges::all_of(selection.spans, [](const auto &span) {
                    return span.intent != PinyinSelectionIntent::Passive;
                });
        }
        whole.kind = correction ? PinyinInputKind::Correction
            : full && abbreviated ? PinyinInputKind::Mixed
            : abbreviated ? PinyinInputKind::Abbreviated : PinyinInputKind::Full;
        if (whole.encodedPinyin.size() <= 32) {
            spans.push_back({std::move(whole), reliableEvidence
                ? PinyinSelectionIntent::ExplicitAlternative
                : PinyinSelectionIntent::ExplicitDefault});
        }
    }
    return spans;
}

bool PinyinContext::cancelTill(size_t pos) {
    bool cancelled = false;
    while (selectedLength() > pos) {
        cancel();
        cancelled = true;
    }
    return cancelled;
}

void PinyinContext::cancel() {
    FCITX_D();
    if (!d->selected_.empty()) {
        d->selected_.pop_back();
        d->selectionLearning_.pop_back();

        // There is no point to reuse any existing matching state.
        // For example, cancel from (tao zi) tao zi to  tao zi tao zi.
        // Even if they share the same prefix, the start state won't be same.
        d->lattice_.clear();
        d->matchState_.clear();
        d->segs_ = SegmentGraph();
    }
    update();
}

State PinyinContext::state() const {
    FCITX_D();
    auto *model = d->ime_->model();
    State state = model->nullState();
    for (const auto &word : d->contextWords_) {
        State temp;
        model->score(state, word, temp);
        state = std::move(temp);
    }
    for (const auto &s : d->selected_) {
        for (const auto &item : s) {
            if (item.word_.word().empty()) {
                continue;
            }
            State temp;
            model->score(state, item.word_, temp);
            state = std::move(temp);
        }
    }
    return state;
}

void PinyinContext::update() {
    FCITX_D();
    if (empty()) {
        clear();
        return;
    }

    if (selected()) {
        d->clearCandidates();
    } else {
        size_t start = 0;
        State state = this->state();
        if (!d->selected_.empty()) {
            start = d->selected_.back().back().offset_;
        }
        SegmentGraph newGraph;
        if (auto spProfile = d->matchState_.shuangpinProfile()) {
            newGraph = PinyinEncoder::parseUserShuangpin(
                userInput().substr(start), *spProfile, d->ime_->fuzzyFlags());
        } else {
            newGraph = PinyinEncoder::parseUserPinyin(
                userInput().substr(start), d->ime_->correctionProfile().get(),
                d->ime_->fuzzyFlags());
        }
        d->segs_.merge(
            newGraph,
            [d](const std::unordered_set<const SegmentGraphNode *> &nodes) {
                d->lattice_.discardNode(nodes);
                d->matchState_.discardNode(nodes);
            });
        auto &graph = d->segs_;

        d->ime_->decoder()->decode(d->lattice_, d->segs_, d->ime_->nbest(),
                                   state, d->ime_->maxDistance(),
                                   d->ime_->minPath(), d->ime_->beamSize(),
                                   d->ime_->frameSize(), &d->matchState_);

        d->clearCandidates();

        // Add n-best result.
        for (size_t i = 0, e = d->lattice_.sentenceSize(); i < e; i++) {
            d->candidates_.push_back(d->lattice_.sentence(i));
        }

        const auto *bos = &graph.start();

        auto beginSize = d->candidates_.size();
        for (size_t i = graph.size(); i > 0; i--) {
            float min = 0;
            float max = -std::numeric_limits<float>::max();
            auto distancePenalty = d->ime_->model()->unknownPenalty() /
                                   PINYIN_DISTANCE_PENALTY_FACTOR;

            // Enumerate over all the lattice node, if from == bos, this is
            // a dictionary word match.
            // Add all words that does not contain pinyin correction.
            for (const auto &graphNode : graph.nodes(i)) {
                auto distance = graph.distanceToEnd(graphNode);
                auto adjust = static_cast<float>(distance) * distancePenalty;
                for (const auto &latticeNode : d->lattice_.nodes(&graphNode)) {
                    if (latticeNode.from() == bos &&
                        !static_cast<const PinyinLatticeNode &>(latticeNode)
                             .isCorrection()) {
                        if (!d->ime_->model()->isNodeUnknown(latticeNode)) {
                            min = std::min(latticeNode.score(), min);
                            max = std::max(latticeNode.score(), max);
                        }
                        d->candidates_.push_back(
                            latticeNode.toSentenceResult(adjust));
                    }
                }
            }

            // Filter correction word based on score
            for (const auto &graphNode : graph.nodes(i)) {
                auto distance = graph.distanceToEnd(graphNode);
                auto adjust = static_cast<float>(distance) * distancePenalty;
                for (const auto &latticeNode : d->lattice_.nodes(&graphNode)) {
                    if (latticeNode.from() == bos &&
                        static_cast<const PinyinLatticeNode &>(latticeNode)
                            .isCorrection()) {
                        if ((latticeNode.score() > min &&
                             latticeNode.score() + d->ime_->maxDistance() >
                                 max) ||
                            static_cast<const PinyinLatticeNode &>(latticeNode)
                                    .encodedPinyin()
                                    .size() <= 2) {
                            d->candidates_.push_back(
                                latticeNode.toSentenceResult(adjust));
                        }
                    }
                }
            }

            // This part is the phrase that's constructable from lattice.
            for (const auto &graphNode : graph.nodes(i)) {
                auto distance = graph.distanceToEnd(graphNode);
                auto adjust = static_cast<float>(distance) * distancePenalty;
                for (const auto &latticeNode : d->lattice_.nodes(&graphNode)) {
                    if (latticeNode.from() != bos &&
                        latticeNode.score() > min &&
                        latticeNode.score() + d->ime_->maxDistance() > max &&
                        !static_cast<const PinyinLatticeNode &>(latticeNode)
                             .anyCorrectionOnPath()) {
                        d->candidates_.push_back(
                            latticeNode.toSentenceResult(adjust));
                    }
                }
            }
        }
        std::sort(d->candidates_.begin() + beginSize, d->candidates_.end(),
                  std::greater<>());
        d->rankCandidates(d->candidates_, d->candidateFeatures_, size());
        {
            auto rankedFeatures = std::move(d->candidateFeatures_);
            d->candidateFeatures_.clear();
            size_t index = 0;
            size_t count = 0;
            const auto limit = d->ime_->wordCandidateLimit();
            std::unordered_set<CandidateDedupByPinyin,
                               CandidateDedupByPinyinHash>
                duplicateByPinyin;
            std::unordered_set<CandidateDedupBySelectRange,
                               CandidateDedupBySelectRangeHash>
                duplicateByRange;
            std::unordered_set<CandidateDedupByPinyin,
                               CandidateDedupByPinyinHash> nbestKeys;
            if (d->scoreProvider_) {
                for (size_t i = 0; i < d->candidates_.size(); ++i) {
                    if (rankedFeatures[i].originalOrder < beginSize) {
                        nbestKeys.insert(candidateDedupByPinyin(d->candidates_[i], true));
                    }
                }
            }
            auto &candidatesSet = d->candidatesSet_;
            candidatesSet.clear();
            std::erase_if(
                d->candidates_,
                [&candidatesSet, &duplicateByPinyin, &duplicateByRange, &index,
                 &count, &rankedFeatures, &nbestKeys, d, beginSize, limit](const SentenceResult &candidate) {
                    const auto featureIndex = index++;
                    bool beforeBeginSize = rankedFeatures[featureIndex].originalOrder < beginSize;
                    auto byPinyin = candidateDedupByPinyin(candidate, bool(d->scoreProvider_));
                    // A ranked dictionary duplicate must not steal an n-best
                    // identity or turn its exempt entry into a limited word.
                    if (!beforeBeginSize && nbestKeys.contains(byPinyin)) {
                        return true;
                    }
                    if (duplicateByPinyin.contains(byPinyin)) {
                        return true;
                    }
                    auto byRange = candidateDedupBySelectRange(candidate);
                    if (duplicateByRange.contains(byRange) &&
                        !d->scoreProvider_ && hasCorrection(candidate)) {
                        return true;
                    }

                    if (!beforeBeginSize && limit) {
                        const bool isSinglePinyinWord =
                            candidate.sentence().size() == 1 &&
                            candidate.sentence()
                                    .front()
                                    ->as<PinyinLatticeNode>()
                                    .encodedPinyin()
                                    .size() == 2;
                        if (!isSinglePinyinWord) {
                            if (count >= limit) {
                                return true;
                            }
                            count++;
                        }
                    }

                    candidatesSet.insert(byPinyin.text_);
                    duplicateByPinyin.insert(std::move(byPinyin));
                    duplicateByRange.insert(std::move(byRange));
                    d->candidateFeatures_.push_back(std::move(rankedFeatures[featureIndex]));
                    return false;
                });
        }

        d->candidatesToCursorNeedUpdate_ = true;
    }

    if (cursor() < selectedLength()) {
        setCursor(selectedLength());
    }
}

bool PinyinContext::selected() const {
    FCITX_D();
    if (userInput().empty()) {
        return false;
    }

    if (!d->selected_.empty()) {
        if (d->selected_.back().back().offset_ == size()) {
            return true;
        }
    }

    return false;
}

std::string PinyinContext::selectedSentence() const {
    FCITX_D();
    std::string ss;
    for (const auto &s : d->selected_) {
        for (const auto &item : s) {
            ss += item.word_.word();
        }
    }
    return ss;
}

size_t PinyinContext::selectedLength() const {
    FCITX_D();
    if (!d->selected_.empty()) {
        return d->selected_.back().back().offset_;
    }
    return 0;
}

std::string PinyinContext::preedit() const {
    return preedit(ime()->preeditMode());
}

std::pair<std::string, size_t> PinyinContext::preeditWithCursor() const {
    return preeditWithCursor(ime()->preeditMode());
}

std::string PinyinContext::preedit(PinyinPreeditMode mode) const {
    return preeditWithCursor(mode).first;
}

std::pair<std::string, size_t>
PinyinContext::preeditWithCursor(PinyinPreeditMode mode) const {
    FCITX_D();
    std::string ss = selectedSentence();
    const auto len = selectedLength();
    auto c = cursor();
    size_t actualCursor = ss.size();
    // should not happen
    c = std::max(c, len);

    auto resultSize = ss.size();

    if (!d->candidates_.empty()) {
        bool first = true;
        for (const auto &node : d->candidates_[0].sentence()) {
            for (auto iter = node->path().begin(),
                      end = std::prev(node->path().end());
                 iter < end; iter++) {
                if (!first) {
                    ss += " ";
                    resultSize += 1;
                } else {
                    first = false;
                }
                auto from = (*iter)->index();
                auto to = (*std::next(iter))->index();
                size_t cursorInPinyin = c - from - len;
                const size_t startPivot = resultSize;
                auto pinyin = d->segs_.segment(from, to);
                MatchedPinyinSyllables syls;
                if (mode == PinyinPreeditMode::Pinyin) {
                    // The reason that we don't use fuzzy flag from option is
                    // that we'd like to keep the preedit as is. Otherwise,
                    // "qign" would be displayed as "qing", which would be
                    // confusing to user about what is actually being typed.
                    syls = useShuangpin()
                               ? PinyinEncoder::shuangpinToSyllables(
                                     pinyin, *ime()->shuangpinProfile(),
                                     PinyinFuzzyFlag::None)
                               : PinyinEncoder::stringToSyllables(
                                     pinyin, PinyinFuzzyFlag::None);
                }
                std::string actualPinyin;
                if (!syls.empty() && !syls.front().second.empty()) {
                    std::string_view candidatePinyin =
                        node->as<PinyinLatticeNode>().encodedPinyin();
                    auto nthPinyin = std::distance(node->path().begin(), iter);
                    PinyinInitial bestInitial = syls[0].first;
                    PinyinFinal bestFinal = syls[0].second[0].first;

                    // Try to match the candidate syllables from all possible
                    // none-fuzzy possible syls.
                    if (static_cast<size_t>((nthPinyin * 2) + 2) <=
                        candidatePinyin.size()) {
                        auto candidateInitial = static_cast<PinyinInitial>(
                            candidatePinyin[nthPinyin * 2]);
                        auto candidateFinal = static_cast<PinyinFinal>(
                            candidatePinyin[(nthPinyin * 2) + 1]);

                        bool found = false;
                        for (const auto &initial : syls) {
                            for (const auto &[final, fuzzy] : initial.second) {
                                if (fuzzy) {
                                    continue;
                                }
                                if (candidateInitial == initial.first &&
                                    (final == PinyinFinal::Invalid ||
                                     candidateFinal == final)) {
                                    bestInitial = initial.first;
                                    if (final != PinyinFinal::Invalid) {
                                        bestFinal = final;
                                    }
                                    found = true;
                                    break;
                                }
                            }
                            if (found) {
                                break;
                            }
                        }
                    }

                    actualPinyin = PinyinEncoder::initialFinalToPinyinString(
                        bestInitial, bestFinal);
                    if (!useShuangpin()) {
                        matchPinyinCase(pinyin, actualPinyin);
                    }
                }
                if (!actualPinyin.empty()) {
                    if (c > from + len && c <= to + len) {
                        if (useShuangpin()) {
                            switch (cursorInPinyin) {
                            case 0:
                                break;
                            case 1:
                                if (pinyin.size() == 2 &&
                                    syls[0].first == PinyinInitial::Zero) {
                                    actualPinyin = fcitx::stringutils::concat(
                                        "_", actualPinyin);
                                }
                                // Zero case, we just append one.
                                if (syls[0].first != PinyinInitial::Zero) {
                                    cursorInPinyin =
                                        PinyinEncoder::initialToString(
                                            syls[0].first)
                                            .size();
                                }
                                break;
                            default:
                                cursorInPinyin = actualPinyin.size();
                                break;
                            }
                        } else {
                            cursorInPinyin =
                                std::min(actualPinyin.size(), cursorInPinyin);
                            cursorInPinyin = fcitx::utf8::ncharByteLength(
                                actualPinyin.begin(), cursorInPinyin);
                        }
                    }
                    ss.append(actualPinyin);
                    resultSize += actualPinyin.size();
                } else {
                    ss.append(pinyin.data(), pinyin.size());
                    resultSize += pinyin.size();
                }
                if (c > from + len && c <= to + len) {
                    actualCursor = startPivot + cursorInPinyin;
                }
            }
        }
    }
    if (c == size()) {
        actualCursor = resultSize;
    }
    return {ss, actualCursor};
}

std::vector<std::string> PinyinContext::selectedWords() const {
    FCITX_D();
    std::vector<std::string> newSentence;
    for (const auto &s : d->selected_) {
        for (const auto &item : s) {
            if (item.type_ != SelectedPinyinType::Separator) {
                newSentence.push_back(item.word_.word());
            }
        }
    }
    return newSentence;
}

std::vector<HistoryBigram::WordWithCode>
PinyinContext::selectedWordsWithPinyin() const {
    FCITX_D();
    std::vector<HistoryBigram::WordWithCode> newSentence;
    for (const auto &s : d->selected_) {
        for (const auto &item : s) {
            if (item.type_ != SelectedPinyinType::Separator) {
                newSentence.emplace_back(item.word_.word(),
                                         item.encodedPinyin());
            }
        }
    }
    return newSentence;
}

std::string PinyinContext::selectedFullPinyin() const {
    FCITX_D();
    std::string pinyin;
    for (const auto &s : d->selected_) {
        for (const auto &item : s) {
            if (!item.encodedPinyin().empty()) {
                if (!pinyin.empty()) {
                    pinyin.push_back('\'');
                }
                pinyin += PinyinEncoder::decodeFullPinyin(item.encodedPinyin());
            }
        }
    }
    return pinyin;
}

std::string PinyinContext::candidateFullPinyin(size_t idx) const {
    FCITX_D();
    return candidateFullPinyin(d->candidates_[idx]);
}

std::string
PinyinContext::candidateFullPinyin(const SentenceResult &candidate) const {
    std::string pinyin;
    for (const auto &node : candidate.sentence()) {
        if (!node->as<PinyinLatticeNode>().encodedPinyin().empty()) {
            if (!pinyin.empty()) {
                pinyin.push_back('\'');
            }
            pinyin += PinyinEncoder::decodeFullPinyin(
                node->as<PinyinLatticeNode>().encodedPinyin());
        }
    }
    return pinyin;
}

void PinyinContext::learn() { learn(PinyinLearnOptions{}); }

void PinyinContext::learn(const PinyinLearnOptions &options) {
    FCITX_D();
    if (!selected()) {
        return;
    }

    auto [result, encodedWordPinyin] = options.learnNewWord
        ? d->learnWord() : std::make_tuple(LearnWordResult::Ignored, std::string{});
    if (!options.updateHistory) {
        return;
    }
    std::vector<HistoryBigram::WordWithCode> newSentence;
    if (result != LearnWordResult::Ignored) {
        // Do not insert custom to history for the first time.
        if (result == LearnWordResult::Normal) {
            // Create new sentence with the whole new learned word.
            newSentence.push_back({sentence(), encodedWordPinyin});
        } else {
            return;
        }
    } else {
        newSentence = selectedWordsWithPinyin();
    }

    if (std::ranges::any_of(newSentence, [](const auto &word) {
            return word.second.empty();
        })) {
        // Don't add to history if there is any non-pinyin word.
        return;
    }

    auto context = contextWordsWithPinyin();
    d->ime_->model()->history().addWithContext(context, std::move(newSentence));
}

void PinyinContext::setContextWords(
    const std::vector<std::string> &contextWords) {
    FCITX_D();
    d->contextWords_.clear();
    appendContextWords(contextWords);
}

void PinyinContext::clearContextWords() {
    FCITX_D();
    d->contextWords_.clear();
}

void PinyinContext::appendContextWords(
    const std::vector<std::string> &contextWords) {
    FCITX_D();

    size_t needed = LanguageModel::maxOrder() - 1;

    for (const auto &word :
         std::span{contextWords}.last(std::min(contextWords.size(), needed))) {
        d->contextWords_.push_back(
            PinyinWordNode({word, ""}, d->ime_->model()->index(word)));
    }
    while (d->contextWords_.size() > needed) {
        d->contextWords_.pop_front();
    }
}

std::vector<std::string> PinyinContext::contextWords() const {
    FCITX_D();
    std::vector<std::string> words;
    words.reserve(d->contextWords_.size());
    for (const auto &word : d->contextWords_) {
        words.push_back(word.word());
    }
    return words;
}

void PinyinContext::setContextWordsWithPinyin(
    const std::vector<HistoryBigram::WordWithCode> &contextWordsWithPinyin) {
    FCITX_D();
    d->contextWords_.clear();
    appendContextWordsWithPinyin(contextWordsWithPinyin);
}

void PinyinContext::appendContextWordsWithPinyin(
    const std::vector<HistoryBigram::WordWithCode> &contextWordsWithPinyin) {
    FCITX_D();

    size_t needed = LanguageModel::maxOrder() - 1;

    for (const auto &word : std::span{contextWordsWithPinyin}.last(
             std::min(contextWordsWithPinyin.size(), needed))) {
        d->contextWords_.push_back(
            PinyinWordNode(word, d->ime_->model()->index(word.first)));
    }
    while (d->contextWords_.size() > needed) {
        d->contextWords_.pop_front();
    }
}

std::vector<HistoryBigram::WordWithCode>
PinyinContext::contextWordsWithPinyin() const {
    FCITX_D();
    std::vector<HistoryBigram::WordWithCode> words;
    words.reserve(d->contextWords_.size());
    for (const auto &word : d->contextWords_) {
        words.push_back({word.word(), word.encodedPinyin()});
    }
    return words;
}

bool PinyinContext::learnWord() { return false; }

PinyinIME *PinyinContext::ime() const {
    FCITX_D();
    return d->ime_;
}
} // namespace libime
