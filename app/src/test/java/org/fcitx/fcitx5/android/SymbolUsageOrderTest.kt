/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android

import kotlinx.serialization.json.Json
import kotlin.math.exp
import kotlin.math.ln
import org.fcitx.fcitx5.android.input.picker.SymbolCommonState
import org.fcitx.fcitx5.android.input.picker.SymbolUsageStat
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class SymbolUsageOrderTest {

    private val day = 86_400_000L

    @Test
    fun frequencyWinsWhenUsesHaveTheSameAge() {
        val state = SymbolCommonState.fromLegacy(listOf("。", "？", "？", "。", "？", "@"), 100)
        assertEquals(listOf("？", "。", "@"), state.automaticItems(now = 100))
    }

    @Test
    fun recencyBreaksEqualScoreTies() {
        val state = SymbolCommonState.fromLegacy(listOf("@", "。", "？", "@", "。", "？"), 100)
        assertEquals(listOf("？", "。", "@"), state.automaticItems(now = 100))
    }

    @Test
    fun equalAndBackwardsTimestampsStillPreserveClickOrder() {
        val state = SymbolCommonState().recordUse("@", 10).recordUse("#", 10).recordUse("$", 1)
        assertEquals(listOf("$", "#", "@"), state.automaticItems(now = 10))
        assertEquals(1.0, state.usage.getValue("$").score, 0.0)
        assertEquals(10L, state.usage.getValue("$").updatedAt)
    }

    @Test
    fun scoreHalvesEveryHalfLifeAndBackwardTimeDoesNotInflateIt() {
        val stat = SymbolUsageStat(count = 10, score = 10.0, updatedAt = day)
        assertEquals(10.0, stat.scoreAt(0, 30), 0.0)
        assertEquals(5.0, stat.scoreAt(31 * day, 30), 1e-10)
        assertEquals(2.5, stat.scoreAt(61 * day, 30), 1e-10)
        assertEquals(1.25, stat.scoreAt(91 * day, 30), 1e-10)
    }

    @Test
    fun selectionDecaysPreviousScoreBeforeAddingOne() {
        val state = SymbolCommonState.fromLegacy(List(10) { "@" }, day)
            .recordUse("@", 31 * day)
        assertEquals(11L, state.usage.getValue("@").count)
        assertEquals(6.0, state.usage.getValue("@").score, 1e-10)
    }

    @Test
    fun recentUseCanOvertakeLargerLifetimeCount() {
        var state = SymbolCommonState.fromLegacy(List(10) { "old" }, day)
        repeat(2) { state = state.recordUse("new", 91 * day) }
        assertEquals(listOf("new", "old"), state.automaticItems(now = 91 * day))
        assertEquals(10L, state.usage.getValue("old").count)
        assertEquals(2L, state.usage.getValue("new").count)
    }

    @Test
    fun changingHalfLifePreservesCurrentScoreAndControlsFutureDecay() {
        val initial = SymbolCommonState.fromLegacy(List(10) { "@" }, day)
        val changed = initial.withHalfLife(10, 31 * day)
        val stat = changed.usage.getValue("@")
        assertEquals(10, changed.halfLifeDays)
        assertEquals(5.0, stat.score, 1e-10)
        assertEquals(5.0, stat.scoreAt(31 * day, changed.halfLifeDays), 1e-10)
        assertEquals(2.5, stat.scoreAt(41 * day, changed.halfLifeDays), 1e-10)
        assertEquals(10L, stat.count)
        assertEquals(initial.usage.getValue("@").lastUsed, stat.lastUsed)
    }

    @Test
    fun multipleChangesAndRestartKeepEachDecayPeriod() {
        val initial = SymbolCommonState.fromLegacy(List(8) { "@" }, day)
        val first = initial.withHalfLife(10, 31 * day)
        val second = first.withHalfLife(20, 41 * day)
        val restarted = Json.decodeFromString<SymbolCommonState>(Json.encodeToString(second))
        assertEquals(2.0, restarted.usage.getValue("@").score, 1e-10)
        assertEquals(1.0, restarted.usage.getValue("@").scoreAt(61 * day, 20), 1e-10)
    }

    @Test
    fun sliderBoundsAreClampedAndDefaultRemainsThirtyDays() {
        val initial = SymbolCommonState()
        assertEquals(30, initial.halfLifeDays)
        assertEquals(1, initial.withHalfLife(0, 0).halfLifeDays)
        assertEquals(180, initial.withHalfLife(1000, 0).halfLifeDays)
        assertEquals(initial, initial.withHalfLife(30, 100))
    }

    @Test
    fun oneDayHalfLifeKeepsRankingAfterElevenHundredDays() {
        val state = SymbolCommonState.fromLegacy(listOf("@", "@", "#"), day)
            .withHalfLife(1, day)
        assertEquals(0.0, state.usage.getValue("@").scoreAt(1100 * day, 1), 0.0)
        assertEquals(0.0, state.usage.getValue("#").scoreAt(1100 * day, 1), 0.0)
        assertEquals(listOf("@", "#"), state.automaticItems(now = 1100 * day))
    }

    @Test
    fun halfLifeChangesAndReloadRetainUnderflowedScoreRatio() {
        val initial = SymbolCommonState.fromLegacy(listOf("@", "@", "#"), day)
            .withHalfLife(1, day)
        val changed = initial.withHalfLife(7, 1100 * day)
        val saved = Json.encodeToString(changed)
        assertTrue(saved.contains("\"logScore\""))
        assertTrue(!saved.contains("Infinity") && !saved.contains("NaN"))
        val loaded = Json.decodeFromString<SymbolCommonState>(saved)
        assertEquals(changed, loaded)
        assertEquals(listOf("@", "#"), loaded.automaticItems(now = 1100 * day))
        val at = loaded.usage.getValue("@")
        val hash = loaded.usage.getValue("#")
        assertTrue(at.logScore!!.isFinite() && hash.logScore!!.isFinite())
        assertEquals(2.0, exp(at.logScore!! - hash.logScore!!), 1e-10)
        assertEquals(2L, at.count)
        assertEquals(initial.usage.getValue("@").lastUsed, at.lastUsed)
        assertEquals(1100 * day, at.updatedAt)

        val changedAgain = loaded.withHalfLife(30, 1114 * day)
        val restarted = Json.decodeFromString<SymbolCommonState>(Json.encodeToString(changedAgain))
        assertEquals(listOf("@", "#"), restarted.automaticItems(now = 1200 * day))
        assertEquals(at.logScore!! - 2 * ln(2.0), restarted.usage.getValue("@").logScore!!, 1e-10)
        assertEquals(
            2.0,
            exp(restarted.usage.getValue("@").logScore!! - restarted.usage.getValue("#").logScore!!),
            1e-10
        )
    }

    @Test
    fun realClicksAfterUnderflowStartNormalScoresAndRecencyStillBreaksTies() {
        val idle = SymbolCommonState.fromLegacy(listOf("@", "@", "#"), day)
            .withHalfLife(1, day).withHalfLife(7, 1100 * day)
        val loaded = Json.decodeFromString<SymbolCommonState>(Json.encodeToString(idle))
        val clicked = loaded.recordUse("#", 1100 * day)
        assertEquals(listOf("#", "@"), clicked.automaticItems(now = 1100 * day))
        assertEquals(2L, clicked.usage.getValue("#").count)
        assertEquals(1.0, clicked.usage.getValue("#").score, 0.0)
        assertEquals(null, clicked.usage.getValue("#").logScore)
        val clickedAgain = clicked.recordUse("@", 1100 * day)
        assertEquals(1.0, clickedAgain.usage.getValue("@").score, 0.0)
        assertEquals(listOf("@", "#"), clickedAgain.automaticItems(now = 1100 * day))
        assertEquals(clickedAgain, Json.decodeFromString<SymbolCommonState>(Json.encodeToString(clickedAgain)))
    }

    @Test
    fun equalTinyScoresStillUseRecencyAndOldV4NeedsNoLogField() {
        val old = """{"usage":{"@":{"count":2,"lastUsed":1,"score":2.0,"updatedAt":86400000},"#":{"count":1,"lastUsed":2,"score":1.0,"updatedAt":86400000}},"halfLifeDays":1}"""
        val loaded = Json.decodeFromString<SymbolCommonState>(old)
        assertEquals(null, loaded.usage.getValue("@").logScore)
        assertEquals(listOf("@", "#"), loaded.automaticItems(now = 1100 * day))
        val tied = SymbolCommonState.fromLegacy(listOf("@", "#"), day)
            .withHalfLife(1, day).withHalfLife(7, 1100 * day)
        assertEquals(listOf("#", "@"), tied.automaticItems(now = 1100 * day))
        val migrated = SymbolCommonState.fromGroupedJson(Json.encodeToString(tied), 1100 * day)
        assertEquals(null, migrated.usage.getValue("@").logScore)
        assertEquals(1.0, migrated.usage.getValue("@").score, 0.0)
        assertEquals(listOf("#", "@"), migrated.automaticItems(now = 1100 * day))
    }

    @Test
    fun inactivityNeverDeletesLearnedSymbolsOrChangesRelativeRanking() {
        val state = SymbolCommonState.fromLegacy(listOf("@", "@", "#"), day)
        assertEquals(listOf("@", "#"), state.automaticItems(now = 91 * day))
        assertEquals(2, state.usage.size)
        assertTrue(state.automaticItems(limit = -1, now = day).isEmpty())
    }
}
