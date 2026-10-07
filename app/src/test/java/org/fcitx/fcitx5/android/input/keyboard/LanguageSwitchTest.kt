/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input.keyboard

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class LanguageSwitchTest {
    @Test
    fun switchesBothWaysAndDoesNotSkipEnglish() {
        val enabled = listOf("keyboard-us", "pinyin")
        assertEquals("keyboard-us", nextLanguageInputMethod(enabled, "pinyin"))
        assertEquals("pinyin", nextLanguageInputMethod(enabled, "keyboard-us"))
    }

    @Test
    fun repeatedSwitchesUseTheActualCurrentIme() {
        val enabled = listOf("keyboard-us", "pinyin")
        var current = "pinyin"
        repeat(10) {
            current = requireNotNull(nextLanguageInputMethod(enabled, current))
            assertEquals(if (it % 2 == 0) "keyboard-us" else "pinyin", current)
        }
    }

    @Test
    fun preservesEnabledOrderAndWrapsWhenMoreImesArePresent() {
        val enabled = listOf("keyboard-us", "pinyin", "shuangpin")
        assertEquals("pinyin", nextLanguageInputMethod(enabled, "keyboard-us"))
        assertEquals("shuangpin", nextLanguageInputMethod(enabled, "pinyin"))
        assertEquals("keyboard-us", nextLanguageInputMethod(enabled, "shuangpin"))
    }

    @Test
    fun staleCurrentImeStartsFromTheFirstEnabledEntry() {
        assertEquals("keyboard-us",
            nextLanguageInputMethod(listOf("keyboard-us", "pinyin"), "removed"))
    }

    @Test
    fun missingOrSingleImeRequiresTheExistingAddImePrompt() {
        assertNull(nextLanguageInputMethod(emptyList(), "pinyin"))
        assertNull(nextLanguageInputMethod(listOf("pinyin"), "pinyin"))
    }
}
