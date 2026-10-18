/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.pow

@Serializable
data class SymbolUsageStat(
    val count: Long = 0,
    val lastUsed: Long = 0,
    val score: Double = count.toDouble(),
    val updatedAt: Long = lastUsed,
    // Natural log is authoritative when the linear score is too small to retain precision.
    val logScore: Double? = null
) {
    fun scoreAt(now: Long, halfLifeDays: Int): Double {
        if (logScore != null) return exp(logScoreAt(now, halfLifeDays))
        return score * 2.0.pow(-elapsedHalfLives(now, halfLifeDays))
    }

    internal fun logScoreAt(now: Long, halfLifeDays: Int): Double =
        (logScore ?: ln(score)) - elapsedHalfLives(now, halfLifeDays) * ln(2.0)

    private fun elapsedHalfLives(now: Long, halfLifeDays: Int): Double =
        (now.toDouble() - updatedAt.toDouble()).coerceAtLeast(0.0) /
            MillisPerDay / halfLifeDays.coerceIn(1, 180)

    private companion object {
        const val MillisPerDay = 86_400_000.0
    }
}

/** Only actual selections create membership; decay never deletes usage statistics. */
@Serializable
data class SymbolCommonState(
    val hidden: Set<String> = emptySet(),
    val usage: Map<String, SymbolUsageStat> = emptyMap(),
    val halfLifeDays: Int = DefaultHalfLifeDays
) {
    fun recordUse(text: String, usedAt: Long = System.currentTimeMillis()): SymbolCommonState {
        if (text.isEmpty()) return this
        val previous = usage[text] ?: SymbolUsageStat()
        // Keep click order separate from decay time, including equal/backwards timestamps.
        val lastUsed = maxOf(usedAt, (usage.values.maxOfOrNull { it.lastUsed } ?: 0) + 1)
        val updatedAt = effectiveTime(usedAt)
        val next = SymbolUsageStat(
            count = previous.count + 1,
            lastUsed = lastUsed,
            // Linear addition is stable here: a subnormal contribution cannot change 1.0.
            // The fresh score is normal, so the old logarithmic fallback is no longer needed.
            score = previous.scoreAt(updatedAt, halfLifeDays) + 1.0,
            updatedAt = updatedAt
        )
        return copy(usage = usage + (text to next))
    }

    fun hide(text: String): SymbolCommonState =
        if (text.isEmpty()) this else copy(hidden = hidden + text)

    fun restore(text: String): SymbolCommonState = copy(hidden = hidden - text)

    /** Preserve current scores; a new half-life controls decay from this moment onwards. */
    fun withHalfLife(days: Int, now: Long = System.currentTimeMillis()): SymbolCommonState {
        val newDays = days.coerceIn(MinHalfLifeDays, MaxHalfLifeDays)
        if (newDays == halfLifeDays) return this
        val time = effectiveTime(now)
        return copy(
            halfLifeDays = newDays,
            usage = usage.mapValues { (_, stat) ->
                val score = stat.scoreAt(time, halfLifeDays)
                val logScore = stat.logScoreAt(time, halfLifeDays)
                stat.copy(
                    score = score,
                    updatedAt = time,
                    logScore = logScore.takeIf { score < java.lang.Double.MIN_NORMAL && it.isFinite() }
                )
            }
        )
    }

    fun automaticItems(
        limit: Int = Int.MAX_VALUE,
        now: Long = System.currentTimeMillis()
    ): List<String> {
        val time = effectiveTime(now)
        val scores = usage.mapValues { (_, stat) -> stat.logScoreAt(time, halfLifeDays) }
        return usage.keys
            .filter { it.isNotEmpty() && it !in hidden && usage.getValue(it).count > 0 }
            .sortedWith(
                compareByDescending<String> { scores.getValue(it) }
                    .thenByDescending { usage.getValue(it).lastUsed }
                    .thenBy { it }
            )
            .take(limit.coerceAtLeast(0))
    }

    private fun effectiveTime(now: Long): Long =
        maxOf(now, usage.values.maxOfOrNull { it.updatedAt } ?: now)

    companion object {
        const val DefaultHalfLifeDays = 30
        const val MinHalfLifeDays = 1
        const val MaxHalfLifeDays = 180

        /** Old lists lack timestamps: start their real counts at migration time. */
        fun fromLegacy(history: List<String>, migratedAt: Long = System.currentTimeMillis()): SymbolCommonState =
            history.fold(SymbolCommonState()) { state, text -> state.recordUse(text, migratedAt) }

        /** Ignore old pin membership, but keep actual counts, hidden state and recency. */
        fun fromGroupedJson(saved: String, migratedAt: Long = System.currentTimeMillis()): SymbolCommonState {
            val old = Json { ignoreUnknownKeys = true }.decodeFromString<SymbolCommonState>(saved)
            return old.copy(
                halfLifeDays = DefaultHalfLifeDays,
                usage = old.usage.mapValues { (_, stat) ->
                    stat.copy(score = stat.count.toDouble(), updatedAt = migratedAt, logScore = null)
                }
            )
        }
    }
}
