/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.drawable.ColorDrawable
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.ScrollView
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.keyboard.BaseKeyboard
import splitties.dimensions.dp

@SuppressLint("ViewConstructor")
class SymbolPickerLayout(context: Context, theme: Theme) : LinearLayout(context) {

    companion object {
        const val ColumnCount = 4
    }

    var onWindowVisibilityChange: ((Boolean) -> Unit)? = null

    override fun onWindowVisibilityChanged(visibility: Int) {
        super.onWindowVisibilityChanged(visibility)
        onWindowVisibilityChange?.invoke(visibility == View.VISIBLE)
    }

    val embeddedKeyboard: BaseKeyboard = PickerLayout.SymbolControls(context, theme)
    val tabsUi = PickerTabsUi(context, theme, vertical = true)
    private val sideColumn = LinearLayout(context).apply {
        orientation = VERTICAL
    }
    val tabsContainer: View = ScrollView(context).apply {
        isFillViewport = false
        isVerticalScrollBarEnabled = false
        overScrollMode = View.OVER_SCROLL_NEVER
        addView(tabsUi.root)
    }
    val grid = RecyclerView(context).apply {
        val recyclerView = this
        layoutManager = GridLayoutManager(context, ColumnCount).apply {
            spanSizeLookup = object : GridLayoutManager.SpanSizeLookup() {
                override fun getSpanSize(position: Int): Int =
                    (recyclerView.adapter as? SymbolPickerAdapter)?.getSpanSize(position) ?: 1
            }
        }
        itemAnimator = null
        overScrollMode = View.OVER_SCROLL_NEVER
        isHorizontalScrollBarEnabled = false
        isVerticalScrollBarEnabled = false
        addItemDecoration(SymbolGridDecoration(theme.dividerColor))
        background = ColorDrawable(theme.keyBackgroundColor)
    }

    init {
        orientation = HORIZONTAL
        val sideWidth = dp(72)
        sideColumn.addView(
            tabsContainer,
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 0.72f)
        )
        sideColumn.addView(
            embeddedKeyboard,
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 0.28f)
        )
        addView(sideColumn, LinearLayout.LayoutParams(sideWidth, ViewGroup.LayoutParams.MATCH_PARENT))
        addView(grid, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f))
    }
}
