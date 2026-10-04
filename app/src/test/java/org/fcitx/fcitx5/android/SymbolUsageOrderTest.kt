/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android

import org.fcitx.fcitx5.android.input.picker.SymbolCommonState
import org.junit.Assert.assertEquals
import org.junit.Test

class SymbolUsageOrderTest {

    @Test
    fun frequencyWinsOverRecency() {
        val state = SymbolCommonState.fromLegacy(listOf("。", "？", "？", "。", "？", "@"), emptyList())
        assertEquals(listOf("？", "。", "@"), state.automaticItems())
    }

    @Test
    fun recencyBreaksFrequencyTies() {
        val state = SymbolCommonState.fromLegacy(listOf("@", "。", "？", "@", "。", "？"), emptyList())
        assertEquals(listOf("？", "。", "@"), state.automaticItems())
    }

    @Test
    fun defaultPinsKeepTheirOrderRegardlessOfUsage() {
        val defaults = listOf("@", "？", "。", "Σ")
        val state = SymbolCommonState.fromLegacy(listOf("。", "。", "@", "、"), defaults)
        assertEquals(defaults, state.pinned)
        assertEquals(listOf("、"), state.automaticItems())
    }

    @Test
    fun unusedSymbolsAreNotArtificiallyAddedToAutomaticSection() {
        val state = SymbolCommonState(pinned = listOf("。", "？"))
        assertEquals(emptyList<String>(), state.automaticItems())
        assertEquals(emptyMap<String, Any>(), state.usage)
    }

    @Test
    fun equalAndBackwardsTimestampsStillPreserveClickOrder() {
        val state = SymbolCommonState().recordUse("@", 10).recordUse("#", 10).recordUse("$", 1)
        assertEquals(listOf("$", "#", "@"), state.automaticItems())
    }
}
