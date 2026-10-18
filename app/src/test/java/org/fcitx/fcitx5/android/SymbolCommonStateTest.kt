/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android

import kotlinx.serialization.json.Json
import org.fcitx.fcitx5.android.input.picker.SymbolCommonState
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SymbolCommonStateTest {

    @Test
    fun freshCommonPageHasNoSymbols() {
        val state = SymbolCommonState()
        assertTrue(state.usage.isEmpty())
        assertTrue(state.automaticItems(now = 0).isEmpty())
        assertEquals(30, state.halfLifeDays)
    }

    @Test
    fun actualSelectionAddsExactlyThatSymbol() {
        val state = SymbolCommonState().recordUse("√", 1)
        assertEquals(listOf("√"), state.automaticItems(now = 1))
        assertEquals(1L, state.usage.getValue("√").count)
        assertEquals(1.0, state.usage.getValue("√").score, 0.0)
    }

    @Test
    fun repeatedClicksDoNotEvictLowFrequencySymbols() {
        var state = SymbolCommonState().recordUse("rare", 1)
        repeat(200) { state = state.recordUse("frequent", 2) }
        assertEquals(listOf("frequent", "rare"), state.automaticItems(now = 2))
        assertEquals(200L, state.usage.getValue("frequent").count)
        assertEquals(1L, state.usage.getValue("rare").count)
    }

    @Test
    fun allSelectedSymbolsAppearAndOptionalLimitDoesNotDeleteStatistics() {
        var state = SymbolCommonState()
        repeat(60) { state = state.recordUse("symbol-$it", 1) }
        assertEquals(60, state.automaticItems(now = 1).size)
        assertEquals(40, state.automaticItems(limit = 40, now = 1).size)
        assertEquals(60, state.usage.size)
        state = state.recordUse("symbol-0", 2)
        assertEquals("symbol-0", state.automaticItems(now = 2).first())
        assertEquals(60, state.usage.size)
    }

    @Test
    fun hidingRetainsStatisticsAndRestoreDoesNotInventUsage() {
        val state = SymbolCommonState().recordUse("@", 1).hide("@").recordUse("@", 2)
        assertTrue("@" in state.hidden)
        assertTrue(state.automaticItems(now = 2).isEmpty())
        assertEquals(2L, state.usage.getValue("@").count)
        assertEquals(listOf("@"), state.restore("@").automaticItems(now = 2))
        assertTrue(SymbolCommonState().hide("#").restore("#").automaticItems().isEmpty())
    }

    @Test
    fun serializationPreservesScoresHalfLifeHiddenAndUsage() {
        val state = SymbolCommonState().recordUse("@", 1).recordUse("#", 2)
            .recordUse("@", 3).hide("#").withHalfLife(14, 4)
        val loaded = Json.decodeFromString<SymbolCommonState>(Json.encodeToString(state))
        assertEquals(state, loaded)
        assertEquals(listOf("@"), loaded.automaticItems(now = 4))
        assertEquals(14, loaded.halfLifeDays)
    }

    @Test
    fun migrationCountsRepeatedEntriesAndKeepsLegacyRecency() {
        val state = SymbolCommonState.fromLegacy(listOf("@", "#", "@", "$", ""), 100)
        assertEquals(listOf("@", "$", "#"), state.automaticItems(now = 100))
        assertEquals(2L, state.usage.getValue("@").count)
        assertEquals(2.0, state.usage.getValue("@").score, 0.0)
        assertFalse("" in state.usage)
    }

    @Test
    fun oldPinsWithoutActualUsageDoNotPopulateCommonPage() {
        val state = SymbolCommonState.fromGroupedJson(
            """{"pinned":["。","？"],"hidden":[],"usage":{}}""", 100
        )
        assertTrue(state.usage.isEmpty())
        assertTrue(state.automaticItems(now = 100).isEmpty())
    }

    @Test
    fun groupedMigrationRetainsActualCountsRecencyAndHiddenStateOnly() {
        val state = SymbolCommonState.fromGroupedJson(
            """{"pinned":["。","？"],"hidden":["#"],"usage":{"。":{"count":2,"lastUsed":10},"@":{"count":1,"lastUsed":20},"#":{"count":3,"lastUsed":30}}}""", 100
        )
        assertEquals(listOf("。", "@"), state.automaticItems(now = 100))
        assertFalse("？" in state.usage)
        assertEquals(2L, state.usage.getValue("。").count)
        assertEquals(10L, state.usage.getValue("。").lastUsed)
        assertEquals(2.0, state.usage.getValue("。").score, 0.0)
        assertEquals(100L, state.usage.getValue("。").updatedAt)
        assertEquals(setOf("#"), state.hidden)
    }

    @Test
    fun emptySelectionsAndManagementDoNotCreateUsage() {
        val initial = SymbolCommonState()
        assertEquals(initial, initial.recordUse("").hide(""))
        assertEquals(initial, initial.hide("#").restore("#"))
    }

    @Test
    fun visibleListsAreSnapshotsUnaffectedByLaterClicks() {
        val state = SymbolCommonState().recordUse("@", 1).recordUse("#", 1)
        val snapshot = state.automaticItems(now = 1)
        val next = state.recordUse("@", 2)
        assertEquals(listOf("#", "@"), snapshot)
        assertEquals(listOf("@", "#"), next.automaticItems(now = 2))
        assertEquals(1L, state.usage.getValue("@").count)
    }
}
