/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import kotlinx.serialization.Serializable

@Serializable
data class SymbolUsageStat(val count: Long = 0, val lastUsed: Long = 0)

/** Membership is independent of usage: ranking never deletes a symbol's statistics. */
@Serializable
data class SymbolCommonState(
    val pinned: List<String> = emptyList(),
    val hidden: Set<String> = emptySet(),
    val usage: Map<String, SymbolUsageStat> = emptyMap()
) {
    fun recordUse(text: String, usedAt: Long = System.currentTimeMillis()): SymbolCommonState {
        if (text.isEmpty()) return this
        val previous = usage[text] ?: SymbolUsageStat()
        // Preserve click order even when timestamps tie or the system clock moves backwards.
        val lastUsed = maxOf(usedAt, (usage.values.maxOfOrNull { it.lastUsed } ?: 0) + 1)
        return copy(usage = usage + (text to SymbolUsageStat(previous.count + 1, lastUsed)))
    }

    fun pin(text: String): SymbolCommonState {
        if (text.isEmpty()) return this
        return copy(pinned = (pinned + text).distinct(), hidden = hidden - text)
    }

    fun unpin(text: String): SymbolCommonState = copy(pinned = pinned - text)

    fun hide(text: String): SymbolCommonState {
        if (text.isEmpty()) return this
        return copy(pinned = pinned - text, hidden = hidden + text)
    }

    fun restore(text: String): SymbolCommonState = copy(hidden = hidden - text)

    fun automaticItems(limit: Int = AutomaticLimit): List<String> = usage.keys
        .filter { it.isNotEmpty() && it !in pinned && it !in hidden && usage.getValue(it).count > 0 }
        .sortedWith(
            compareByDescending<String> { usage.getValue(it).count }
                .thenByDescending { usage.getValue(it).lastUsed }
                .thenBy { it }
        )
        .take(limit.coerceAtLeast(0))

    companion object {
        const val AutomaticLimit = 40

        /** Both previous preference formats store entries oldest first. */
        fun fromLegacy(history: List<String>, defaults: List<String>): SymbolCommonState =
            history.foldIndexed(SymbolCommonState(pinned = defaults.distinct())) { index, state, text ->
                state.recordUse(text, index.toLong() + 1)
            }
    }
}
