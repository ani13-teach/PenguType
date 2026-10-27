/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef _FCITX_LIBIME_PINYIN_PINYINLEARNING_H_
#define _FCITX_LIBIME_PINYIN_PINYINLEARNING_H_

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace libime {
enum class PinyinInputKind { Full, Abbreviated, Mixed, Correction };
enum class PinyinSelectionIntent { Passive, ExplicitDefault, ExplicitAlternative };
enum class PinyinSelectionSource { Automatic, DefaultAcceptance, DirectSelection };

// Owning snapshots: providers and learning consumers may retain these values.
struct PinyinCandidateFeature {
    std::string input;
    std::string text;
    std::string encodedPinyin;
    PinyinInputKind kind = PinyinInputKind::Full;
    size_t from = 0, to = 0;
    // Ranking score replayed from PinyinContext::state() along the actual path,
    // including every node cost. All full-input candidates include EOS; partial
    // input (also at a cursor) excludes EOS and retains the distance penalty.
    // Compare only within the same [from, to) range. SentenceResult::score() and
    // its n-best identity/path are unchanged. Atomic parts inherit this score
    // from their whole candidate; they are alignment evidence, not new paths.
    float baseScore = 0;
    size_t originalOrder = 0;
    // Read-only boundary used by the final visible ranking layer.
    unsigned spellingTier = 0;
    // Reliable, contiguous one-syllable/one-character lattice alignment only.
    // At most 35 atomic items; every item's parts is empty. Empty means unknown.
    std::vector<PinyinCandidateFeature> parts;
};
struct PinyinSelectionSnapshot {
    PinyinCandidateFeature chosen;
    PinyinCandidateFeature shownDefault;
    PinyinSelectionIntent intent = PinyinSelectionIntent::Passive;
    PinyinSelectionSource source = PinyinSelectionSource::Automatic;
};
struct PinyinLearningSpan {
    PinyinCandidateFeature chosen;
    PinyinSelectionIntent intent = PinyinSelectionIntent::Passive;
};
struct PinyinLearnOptions {
    bool learnNewWord = true;
    bool updateHistory = true;
};
// Additive ranking score, clamped to [-16, 16]; non-finite values add nothing.
using PinyinCandidateScoreProvider =
    std::function<float(const PinyinCandidateFeature &)>;
} // namespace libime

#endif // _FCITX_LIBIME_PINYIN_PINYINLEARNING_H_
