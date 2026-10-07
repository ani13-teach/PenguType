/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input.keyboard

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Typeface
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView
import org.fcitx.fcitx5.android.core.InputMethodEntry
import org.fcitx.fcitx5.android.data.theme.Theme
import splitties.views.dsl.constraintlayout.centerInParent
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.core.add
import splitties.views.dsl.core.wrapContent

@SuppressLint("ViewConstructor")
class LanguageKeyView(ctx: Context, theme: Theme, def: KeyDef.Appearance) :
    KeyView(ctx, theme, def) {

    private fun label(value: String) = TextView(context).apply {
        text = value
        isClickable = false
        isFocusable = false
        background = null
        includeFontPadding = false
        gravity = Gravity.CENTER
        setTypeface(typeface, Typeface.NORMAL)
        setTextColor(theme.altKeyTextColor)
    }

    val chineseText = label("中")
    val englishText = label("英")
    private val separatorText = label("/").apply {
        setTextSize(TypedValue.COMPLEX_UNIT_DIP, 10f)
    }

    init {
        val labels = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            layoutDirection = View.LAYOUT_DIRECTION_LTR
            isBaselineAligned = false
            isClickable = false
            isFocusable = false
            listOf(chineseText, separatorText, englishText).forEach {
                addView(it, LinearLayout.LayoutParams(wrapContent, wrapContent))
            }
        }
        appearanceView.apply {
            add(labels, lParams(wrapContent, wrapContent) {
                centerInParent()
            })
        }
        // No active language until an actual input-method entry is supplied.
        updateLabel(chineseText, null)
        updateLabel(englishText, null)
    }

    fun updateInputMethod(ime: InputMethodEntry) {
        val code = ime.languageCode.lowercase()
        val chinese = code.startsWith("zh")
        val english = code.startsWith("en")
        updateLabel(chineseText, if (chinese || english) chinese else null)
        updateLabel(englishText, if (chinese || english) english else null)
    }

    private fun updateLabel(label: TextView, active: Boolean?) {
        label.setTextSize(TypedValue.COMPLEX_UNIT_DIP, when (active) {
            true -> 18f
            false -> 11f
            null -> 14f
        })
        // setTypeface(currentBoldFace, NORMAL) retains the bold face on Android.
        label.typeface = Typeface.create(label.typeface,
            if (active == true) Typeface.BOLD else Typeface.NORMAL)
        label.setTextColor(if (active == true) theme.keyTextColor else theme.altKeyTextColor)
    }
}
