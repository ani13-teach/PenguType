// SPDX-License-Identifier: LGPL-2.1-or-later
#ifndef FCITX_PINYIN_CANDIDATEORDER_H
#define FCITX_PINYIN_CANDIDATEORDER_H

namespace fcitx {
// Compare candidates consuming the same input; decoder spelling quality takes
// precedence over the soft template's score anchor.
inline bool softTemplateBefore(unsigned tier, double score,
                               unsigned otherTier, double otherScore) {
    return tier < otherTier || (tier == otherTier && score > otherScore);
}
} // namespace fcitx
#endif
