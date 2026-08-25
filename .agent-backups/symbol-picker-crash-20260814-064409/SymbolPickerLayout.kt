/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.view.View
import android.widget.ScrollView
import androidx.constraintlayout.widget.ConstraintLayout
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.keyboard.BaseKeyboard
import splitties.dimensions.dp
import splitties.views.dsl.constraintlayout.below
import splitties.views.dsl.constraintlayout.bottomOfParent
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
class SymbolPickerLayout(context: Context, theme: Theme) : ConstraintLayout(context) {

    companion object {
        const val ColumnCount = 4
    }

    val embeddedKeyboard: BaseKeyboard = PickerLayout.SymbolControls(context, theme)
    val tabsUi = PickerTabsUi(context, theme, vertical = true)
    val tabsContainer: View = ScrollView(context).apply {
        isFillViewport = false
        isVerticalScrollBarEnabled = false
        overScrollMode = View.OVER_SCROLL_NEVER
        addView(tabsUi.root)
    }
    val grid = view(::RecyclerView) {
        layoutManager = GridLayoutManager(context, ColumnCount)
        itemAnimator = null
        overScrollMode = View.OVER_SCROLL_NEVER
        isHorizontalScrollBarEnabled = false
        isVerticalScrollBarEnabled = false
        addItemDecoration(SymbolGridDecoration(ColumnCount, theme.dividerColor))
        background = ColorDrawable(theme.keyBackgroundColor)
    }

    init {
        val sideWidth = dp(72)
        add(tabsContainer, lParams(sideWidth, matchConstraints) {
            startOfParent()
            topOfParent()
            endToStartOf(grid)
            matchConstraintPercentHeight = 0.72f
        })
        add(embeddedKeyboard, lParams(sideWidth, matchConstraints) {
            startOfParent()
            below(tabsContainer)
            bottomOfParent()
        })
        add(grid, lParams(matchConstraints, matchConstraints) {
            startToEndOf(tabsContainer)
            endOfParent()
            topOfParent()
            bottomOfParent()
        })
    }
}
