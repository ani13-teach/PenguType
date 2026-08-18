/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2021-2023 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input.keyboard

import android.annotation.SuppressLint
import android.content.Context
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.popup.PopupAction
import splitties.views.imageResource

@SuppressLint("ViewConstructor")
class NumberKeyboard(
    context: Context,
    theme: Theme,
) : BaseKeyboard(context, theme, Layout) {

    companion object {
        const val Name = "Number"

        private val OperatorColumnKeyWidth = 0.15f
        private val NumberKeyWidth = 0f
        private val LayoutSwitchKeyWidth = 0.35f
        private val SideKeyWidth = 0.15f

        val Layout: List<List<KeyDef>> = listOf(
            listOf(
                NumPadKey("·", 0xffae, 23f, OperatorColumnKeyWidth, KeyDef.Appearance.Variant.Alternative),
                NumPadKey("1", 0xffb1, 30f, NumberKeyWidth),
                NumPadKey("2", 0xffb2, 30f, NumberKeyWidth),
                NumPadKey("3", 0xffb3, 30f, NumberKeyWidth),
                BackspaceKey(SideKeyWidth)
            ),
            listOf(
                NumPadKey("/", 0xffaf, 23f, OperatorColumnKeyWidth, KeyDef.Appearance.Variant.Alternative),
                NumPadKey("4", 0xffb4, 30f, NumberKeyWidth),
                NumPadKey("5", 0xffb5, 30f, NumberKeyWidth),
                NumPadKey("6", 0xffb6, 30f, NumberKeyWidth),
                SymbolKey("*", SideKeyWidth, KeyDef.Appearance.Variant.Alternative, emptyArray())
            ),
            listOf(
                NumPadKey("+", 0xffab, 23f, OperatorColumnKeyWidth, KeyDef.Appearance.Variant.Alternative),
                NumPadKey("7", 0xffb7, 30f, NumberKeyWidth),
                NumPadKey("8", 0xffb8, 30f, NumberKeyWidth),
                NumPadKey("9", 0xffb9, 30f, NumberKeyWidth),
                SymbolKey("#", SideKeyWidth, KeyDef.Appearance.Variant.Alternative, emptyArray())
            ),
            listOf(
                NumPadKey("−", 0xffad, 23f, OperatorColumnKeyWidth, KeyDef.Appearance.Variant.Alternative),
                LayoutSwitchKey("返回", TextKeyboard.Name, LayoutSwitchKeyWidth, KeyDef.Appearance.Variant.Alternative),
                NumPadKey("0", 0xffb0, 30f, NumberKeyWidth),
                MiniSpaceKey(NumberKeyWidth),
                ReturnKey(SideKeyWidth)
            )
        )
    }

    val backspace: ImageKeyView by lazy { findViewById(R.id.button_backspace) }
    val space: ImageKeyView by lazy { findViewById(R.id.button_mini_space) }
    val `return`: ImageKeyView by lazy { findViewById(R.id.button_return) }

    override fun onReturnDrawableUpdate(returnDrawable: Int) {
        `return`.img.imageResource = returnDrawable
    }

    @SuppressLint("MissingSuperCall")
    override fun onPopupAction(action: PopupAction) {
        // leave empty on purpose to disable popup in NumberKeyboard
    }

}