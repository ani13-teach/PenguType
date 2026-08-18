/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android

import org.fcitx.fcitx5.android.input.picker.SymbolUsageOrder
import org.junit.Assert.assertEquals
import org.junit.Test

class SymbolUsageOrderTest {

    private val fallback = listOf("@", "？", "。", "Σ")

    @Test
    fun frequencyWinsOverRecency() {
        val history = listOf("。", "？", "？", "。", "？", "@")

        assertEquals(listOf("？", "。", "@", "Σ"), SymbolUsageOrder.build(history, fallback))
    }

    @Test
    fun recencyBreaksFrequencyTies() {
        val history = listOf("@", "。", "？", "@", "。", "？")

        assertEquals(listOf("？", "。", "@", "Σ"), SymbolUsageOrder.build(history, fallback))
    }

    @Test
    fun simulatedSignalsProduceFrequencyOrder() {
        val history = listOf("@", "。", "、", "@", "。", "@")

        assertEquals(listOf("@", "。", "、", "？", "Σ"), SymbolUsageOrder.build(history, fallback))
    }

    @Test
    fun fallbackOrderIsStableForUnusedSymbols() {
        assertEquals(fallback, SymbolUsageOrder.build(emptyList(), fallback))
    }
}
