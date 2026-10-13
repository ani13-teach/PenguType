// SPDX-License-Identifier: LGPL-2.1-or-later
#ifndef FCITX_PINYIN_PERSONALIZATION_H
#define FCITX_PINYIN_PERSONALIZATION_H

#include <cstdint>
#include <iosfwd>
#include <memory>
#include <string>
#include <vector>

namespace fcitx::personalization {

enum class InputKind { Full, Abbreviated, Mixed, Correction };
enum class Intent { Passive, Default, Alternative };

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
using LearningId = uint64_t;

// Standard C++17 only. Call from one engine thread. All scores are finite,
// nonnegative and <= 16; manual pin ordering belongs to the caller.
class PreferenceStore {
public:
    PreferenceStore();
    ~PreferenceStore();
    PreferenceStore(const PreferenceStore &);
    PreferenceStore &operator=(const PreferenceStore &);
    PreferenceStore(PreferenceStore &&) noexcept;
    PreferenceStore &operator=(PreferenceStore &&) noexcept;

    // Full/abbreviated/mixed inputs share bounded explicit word preferences
    // only with the same nonempty resolved pronunciation and scheme. Correction
    // inputs and pronunciation-less custom entries keep exact-input strength.
    float score(const Query &) const;
    // One completed, non-sensitive submission = one event, including an empty
    // batch. Duplicate identities within a batch count once (strongest intent).
    // Returns zero for oversized batches or exhausted event identifiers.
    LearningId observe(const std::vector<Observation> &);
    // Replays the most recent 64 events without this batch, including its
    // decay and saturation effects. IDs are process-local and not persisted.
    bool undo(LearningId);
    // Ordinary inputs: removes every spelling of this text/pronunciation/scheme
    // in every context. Correction or unknown-reading inputs: exact identity
    // only. Also clears shared lexical evidence; establishes a new undo boundary.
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
