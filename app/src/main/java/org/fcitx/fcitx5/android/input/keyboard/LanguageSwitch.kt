/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input.keyboard

/** The on-screen switch cycles all enabled IMEs, including the English keyboard. */
internal fun nextLanguageInputMethod(enabled: List<String>, current: String): String? {
    if (enabled.size < 2) return null
    return enabled[(enabled.indexOf(current) + 1) % enabled.size]
}
