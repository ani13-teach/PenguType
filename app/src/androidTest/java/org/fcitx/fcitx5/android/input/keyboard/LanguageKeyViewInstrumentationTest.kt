/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input.keyboard

import android.graphics.Typeface
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.test.platform.app.InstrumentationRegistry
import org.fcitx.fcitx5.android.core.InputMethodEntry
import org.fcitx.fcitx5.android.data.theme.ThemeManager
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.roundToInt

/** In-memory UI only: no engine, IME selection, preference writes or user-data changes. */
class LanguageKeyViewInstrumentationTest {
    private fun withKey(block: (LanguageKeyView) -> Unit) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        instrumentation.runOnMainSync {
            // FcitxApplication has already initialized AppPrefs and ThemeManager.
            block(LanguageKeyView(
                instrumentation.targetContext,
                ThemeManager.activeTheme,
                LanguageKey().appearance
            ))
        }
    }

    private fun entry(language: String) = InputMethodEntry(
        uniqueName = "test-$language",
        name = "Test",
        icon = "",
        nativeName = "",
        label = "",
        languageCode = language,
        addon = "",
        isConfigurable = false
    )

    private fun assertLabel(label: TextView, dp: Float, bold: Boolean, color: Int) {
        assertEquals(dp * label.resources.displayMetrics.density, label.textSize, 0.01f)
        assertEquals(if (bold) Typeface.BOLD else Typeface.NORMAL, label.typeface.style)
        assertEquals(color, label.currentTextColor)
        assertFalse(label.isClickable)
        assertFalse(label.isFocusable)
    }

    @Test
    fun actualLanguageEntryReversesEmphasisAndOtherLanguagesAreNeutral() = withKey { key ->
        assertEquals("中", key.chineseText.text.toString())
        assertEquals("英", key.englishText.text.toString())
        assertEquals(0.13f, key.def.percentWidth, 0f)
        assertLabel(key.chineseText, 14f, false, key.theme.altKeyTextColor)
        assertLabel(key.englishText, 14f, false, key.theme.altKeyTextColor)

        key.updateInputMethod(entry("ZH_CN"))
        assertLabel(key.chineseText, 18f, true, key.theme.keyTextColor)
        assertLabel(key.englishText, 11f, false, key.theme.altKeyTextColor)

        key.updateInputMethod(entry("EN-US"))
        assertLabel(key.chineseText, 11f, false, key.theme.altKeyTextColor)
        assertLabel(key.englishText, 18f, true, key.theme.keyTextColor)

        // Neither a third language nor an unknown language should pretend to be English.
        for (language in listOf("fr", "")) {
            key.updateInputMethod(entry(language))
            assertLabel(key.chineseText, 14f, false, key.theme.altKeyTextColor)
            assertLabel(key.englishText, 14f, false, key.theme.altKeyTextColor)
        }
        key.updateInputMethod(entry("zh-TW"))
        assertLabel(key.chineseText, 18f, true, key.theme.keyTextColor)
        assertLabel(key.englishText, 11f, false, key.theme.altKeyTextColor)
    }

    @Test
    fun labelsFitInsideUnchangedPresetWidthAt360DpKeyboardWidth() = withKey { key ->
        val density = key.resources.displayMetrics.density
        val width = (360f * density * key.def.percentWidth).roundToInt()
        val height = (56f * density).roundToInt()
        val row = key.chineseText.parent as ViewGroup
        val appearance = row.parent as ViewGroup
        val separator = row.getChildAt(1) as TextView
        assertEquals("/", separator.text.toString())
        assertLabel(separator, 10f, false, key.theme.altKeyTextColor)
        assertEquals(3, row.childCount)

        for (language in listOf("zh_CN", "en_US", "fr")) {
            key.updateInputMethod(entry(language))
            key.measure(
                View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.EXACTLY)
            )
            key.layout(0, 0, width, height)
            val availableWidth = appearance.width - appearance.paddingLeft - appearance.paddingRight
            assertTrue("$language: labels exceed available key width", row.width <= availableWidth)
            assertTrue(row.left >= appearance.paddingLeft)
            assertTrue(row.right <= appearance.width - appearance.paddingRight)
            for (i in 0 until row.childCount) {
                val label = row.getChildAt(i) as TextView
                assertTrue("$language: label clipped", label.paint.measureText(label.text.toString()) <=
                    label.width - label.paddingLeft - label.paddingRight + 1f)
                assertTrue(label.left >= 0 && label.right <= row.width)
            }
        }
    }
}
