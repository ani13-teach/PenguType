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
    fun repeatedClicksDoNotEvictLowFrequencySymbols() {
        var state = SymbolCommonState().recordUse("rare", 1)
        repeat(200) { state = state.recordUse("frequent", it.toLong() + 2) }
        assertEquals(listOf("frequent", "rare"), state.automaticItems())
        assertEquals(200L, state.usage.getValue("frequent").count)
        assertEquals(1L, state.usage.getValue("rare").count)
    }

    @Test
    fun automaticDisplayLimitDoesNotDeleteStatistics() {
        var state = SymbolCommonState()
        repeat(60) { state = state.recordUse("symbol-$it", it.toLong() + 1) }
        assertEquals(40, state.automaticItems().size)
        assertEquals(60, state.usage.size)
        state = state.recordUse("symbol-0", 100)
        assertEquals("symbol-0", state.automaticItems().first())
        assertEquals(60, state.usage.size)
    }

    @Test
    fun pinsAndHiddenItemsDoNotUseAutomaticDisplaySlots() {
        var state = SymbolCommonState(pinned = listOf("pinned")).recordUse("pinned", 1)
        repeat(45) { state = state.recordUse("symbol-$it", it.toLong() + 2) }
        state = state.hide("symbol-44")
        val automatic = state.automaticItems()
        assertEquals(40, automatic.size)
        assertFalse("pinned" in automatic)
        assertFalse("symbol-44" in automatic)
        assertEquals("symbol-43", automatic.first())
    }

    @Test
    fun pinningAppendsOnceAndNeverChangesExistingPinOrder() {
        val state = SymbolCommonState(pinned = listOf("。", "？"))
            .pin("@").pin("。").pin("@")
            .recordUse("？", 1).recordUse("@", 2)
        assertEquals(listOf("。", "？", "@"), state.pinned)
        assertTrue(state.automaticItems().isEmpty())
    }

    @Test
    fun unpinMovesUsedSymbolToAutomaticWithoutLosingCounts() {
        val state = SymbolCommonState(pinned = listOf("。")).recordUse("。", 1).unpin("。")
        assertTrue(state.pinned.isEmpty())
        assertEquals(listOf("。"), state.automaticItems())
        assertEquals(1L, state.usage.getValue("。").count)
    }

    @Test
    fun hideUnpinsButKeepsStatisticsEvenAfterMoreClicks() {
        val state = SymbolCommonState(pinned = listOf("@"))
            .recordUse("@", 1).hide("@").recordUse("@", 2)
        assertTrue(state.pinned.isEmpty())
        assertTrue("@" in state.hidden)
        assertTrue(state.automaticItems().isEmpty())
        assertEquals(2L, state.usage.getValue("@").count)
        assertEquals(listOf("@"), state.restore("@").automaticItems())
    }

    @Test
    fun pinningHiddenSymbolRestoresItToPinnedSectionOnly() {
        val state = SymbolCommonState().recordUse("@", 1).hide("@").pin("@")
        assertEquals(listOf("@"), state.pinned)
        assertTrue(state.hidden.isEmpty())
        assertTrue(state.automaticItems().isEmpty())
    }

    @Test
    fun explicitEmptyPinsStayEmptyAcrossSerialization() {
        val state = SymbolCommonState(pinned = listOf("。")).unpin("。")
        val loaded = Json.decodeFromString<SymbolCommonState>(Json.encodeToString(state))
        assertTrue(loaded.pinned.isEmpty())
    }

    @Test
    fun serializationPreservesPinsHiddenAndUsage() {
        val state = SymbolCommonState(pinned = listOf("。", "？"))
            .recordUse("@", 1).recordUse("#", 2).recordUse("@", 3).hide("#")
        val loaded = Json.decodeFromString<SymbolCommonState>(Json.encodeToString(state))
        assertEquals(state, loaded)
        assertEquals(listOf("@"), loaded.automaticItems())
        assertEquals(listOf("。", "？"), loaded.pinned)
    }

    @Test
    fun migrationCountsRepeatedEntriesAndKeepsLegacyRecency() {
        val state = SymbolCommonState.fromLegacy(listOf("@", "#", "@", "$", ""), listOf("。", "。"))
        assertEquals(listOf("。"), state.pinned)
        assertEquals(listOf("@", "$", "#"), state.automaticItems())
        assertEquals(2L, state.usage.getValue("@").count)
        assertFalse("" in state.usage)
    }

    @Test
    fun emptyAndUnseenSymbolsDoNotCreateUsageWhenManaged() {
        val initial = SymbolCommonState()
        assertEquals(initial, initial.recordUse("").pin("").hide(""))
        val state = initial.pin("@").hide("#").restore("#").unpin("@")
        assertEquals(initial, state)
    }

    @Test
    fun visibleListsAreSnapshotsUnaffectedByLaterClicks() {
        val state = SymbolCommonState().recordUse("@", 1).recordUse("#", 2)
        val snapshot = state.automaticItems()
        val next = state.recordUse("@", 3)
        assertEquals(listOf("#", "@"), snapshot)
        assertEquals(listOf("@", "#"), next.automaticItems())
        assertEquals(1L, state.usage.getValue("@").count)
    }
}
