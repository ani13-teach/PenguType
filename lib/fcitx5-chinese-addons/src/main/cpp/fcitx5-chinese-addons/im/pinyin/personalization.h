// SPDX-License-Identifier: LGPL-2.1-or-later
#ifndef FCITX_PINYIN_PERSONALIZATION_H
#define FCITX_PINYIN_PERSONALIZATION_H

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

namespace fcitx::personalization {

enum class InputKind { Full, Abbreviated, Mixed, Correction };
enum class Intent { Passive, Default, Alternative, ActiveDefault };
enum class CompositionOrigin { SameComposition, AdjacentCommits };

struct Query {
    std::string input;
    std::string text;
    std::string encodedPinyin;
    std::string scheme;
    InputKind kind = InputKind::Full;
    // Opaque, bounded ASCII identifier of a reliable, hashed context. Never
    // supply surrounding text here. Empty means no reliable context.
    std::string contextKey;
};
struct Observation {
    Query query;
    Intent intent = Intent::Passive;
};
struct CompositionObservation {
    Query query;
    CompositionOrigin origin = CompositionOrigin::SameComposition;
};
using LearningId = uint64_t;
struct Rank {
    unsigned count = 0;
    unsigned target = 0; // One-based; zero means no learned rank.
    uint64_t sequence = 0;
    unsigned priority = 0;
};
struct RankCandidate {
    Query query;
    bool fixed = false;
    size_t boundary = 0;
};
// Returns original indices. Fixed slots and boundary groups never move.
std::vector<size_t> rankCandidates(const std::vector<RankCandidate> &,
                                 const class PreferenceStore &);

// Standard C++17 only. Call from one engine thread. Manual pin ordering
// belongs to the caller. Verified normal spellings share cumulative counts;
// recent-choice streaks remain specific to the exact spelling.
class PreferenceStore {
public:
    PreferenceStore();
    ~PreferenceStore();
    PreferenceStore(const PreferenceStore &);
    PreferenceStore &operator=(const PreferenceStore &);
    PreferenceStore(PreferenceStore &&) noexcept;
    PreferenceStore &operator=(PreferenceStore &&) noexcept;

    // Legacy diagnostic support only; never added to decoder scores.
    float score(const Query &) const;
    Rank rank(const Query &) const;
    bool needsLegacyBackup() const;
    unsigned loadedVersion() const;
    // Exact identities count once per event, using the strongest intent.
    // Returns zero for ineffective/oversized batches or exhausted identifiers.
    LearningId observe(const std::vector<Observation> &,
                       const std::vector<CompositionObservation> & = {});
    std::vector<Query> learnedPhrases() const;
    void clearPhrases();
    void clearLearned();
    // Replays the most recent 64 effective batches. IDs are process-local.
    bool undo(LearningId);
    // Removes only this exact identity and establishes a new undo boundary.
    void forget(const Query &);
    void setManualPin(const std::string &input, const std::string &text,
                      bool pinned);
    bool isManualPinned(const std::string &input,
                        const std::string &text) const;
    // Versioned, bounded format; failure leaves the current store untouched.
    // Persist with the caller's atomic-save facility. Successful load is clean
    // and establishes an undo boundary; pins are persisted independently.
    bool load(std::istream &);
    bool save(std::ostream &) const;
    bool dirty() const;
    void markSaved();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fcitx::personalization
#endif
