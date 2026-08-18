/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2021-2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input.picker

import android.annotation.SuppressLint
import android.content.Context
import android.view.View
import android.widget.ScrollView
import androidx.constraintlayout.widget.ConstraintLayout
import androidx.viewpager2.widget.ViewPager2
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.keyboard.BaseKeyboard
import org.fcitx.fcitx5.android.input.keyboard.KeyAction
import org.fcitx.fcitx5.android.input.keyboard.KeyDef
import org.fcitx.fcitx5.android.input.keyboard.LayoutSwitchKey
import org.fcitx.fcitx5.android.input.keyboard.ReturnKey
import org.fcitx.fcitx5.android.input.keyboard.SpaceKey
import org.fcitx.fcitx5.android.input.keyboard.TextKeyboard
import splitties.dimensions.dp
import splitties.views.dsl.constraintlayout.above
import splitties.views.dsl.constraintlayout.below
import splitties.views.dsl.constraintlayout.bottomOfParent
import splitties.views.dsl.constraintlayout.centerHorizontally
import splitties.views.dsl.constraintlayout.endOfParent
import splitties.views.dsl.constraintlayout.endToStartOf
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.matchConstraints
import splitties.views.dsl.constraintlayout.startOfParent
import splitties.views.dsl.constraintlayout.startToEndOf
import splitties.views.dsl.constraintlayout.topOfParent
import splitties.views.dsl.core.add
import splitties.views.dsl.core.view

@SuppressLint("ViewConstructor")
class PickerLayout(
    context: Context,
    theme: Theme,
    switchKey: KeyDef,
    private val verticalCategories: Boolean = false
) : ConstraintLayout(context) {

    class Keyboard(context: Context, theme: Theme, switchKey: KeyDef) : BaseKeyboard(
        context, theme, listOf(
            listOf(
                LayoutSwitchKey("ABC", TextKeyboard.Name),
                PunctuationKey(","),
                switchKey,
                SpaceKey(),
                PunctuationKey("."),
                ReturnKey()
            )
        )
    ) {
        class PunctuationKey(symbol: String) : KeyDef(
            Appearance.Text(
                displayText = symbol,
                textSize = 23f,
                percentWidth = 0.1f,
                variant = Appearance.Variant.Alternative
            ),
            setOf(Behavior.Press(KeyAction.FcitxKeyAction(symbol)))
        )
    }

    class SymbolControls(context: Context, theme: Theme) : BaseKeyboard(
        context, theme, listOf(
            listOf(LayoutSwitchKey("返回", TextKeyboard.Name, 1f)),
            listOf(
                KeyDef(
                    KeyDef.Appearance.Text(
                        displayText = "",
                        textSize = 0f,
                        percentWidth = 1f,
                        border = KeyDef.Appearance.Border.Off,
                        margin = false
                    ),
                    emptySet()
                )
            )
        )
    )

    val embeddedKeyboard: BaseKeyboard = if (verticalCategories) {
        SymbolControls(context, theme)
    } else {
        Keyboard(context, theme, switchKey)
    }
    val pager = view(::ViewPager2) { }
    val tabsUi = PickerTabsUi(context, theme, verticalCategories)
    val tabsContainer: View = if (verticalCategories) {
        ScrollView(context).apply {
            isFillViewport = false
            isVerticalScrollBarEnabled = true
            addView(tabsUi.root)
        }
    } else {
        tabsUi.root
    }
    val paginationUi = PickerPaginationUi(context, theme)

    init {
        if (verticalCategories) {
            val sideWidth = dp(72)
            add(tabsContainer, lParams(sideWidth, matchConstraints) {
                startOfParent()
                topOfParent()
                endToStartOf(pager)
                matchConstraintPercentHeight = 0.72f
            })
            add(embeddedKeyboard, lParams(sideWidth, matchConstraints) {
                startOfParent()
                below(tabsContainer)
                bottomOfParent()
            })
            add(pager, lParams(matchConstraints, matchConstraints) {
                startToEndOf(tabsContainer)
                endOfParent()
                topOfParent()
                bottomOfParent()
            })
            add(paginationUi.root, lParams(matchConstraints, dp(2)) {
                startToEndOf(tabsContainer)
                endOfParent()
                bottomOfParent()
            })
        } else {
            add(pager, lParams {
                topOfParent()
                centerHorizontally()
                above(embeddedKeyboard)
            })
            add(embeddedKeyboard, lParams {
                below(pager)
                centerHorizontally()
                bottomOfParent()
                matchConstraintPercentHeight = 0.25f
            })
            add(paginationUi.root, lParams(matchConstraints, dp(2)) {
                centerHorizontally()
                below(pager, dp(-1))
            })
        }
    }
}
