/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.graphics.Canvas
import android.graphics.Paint
import android.view.View
import androidx.annotation.ColorInt
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import splitties.dimensions.dp
import kotlin.math.max

/** Draws the flat cell separators used by the vertically scrolling symbol grid. */
class SymbolGridDecoration(
    @ColorInt dividerColor: Int
) : RecyclerView.ItemDecoration() {

    private val paint = Paint().apply { color = dividerColor }

    override fun onDraw(canvas: Canvas, parent: RecyclerView, state: RecyclerView.State) {
        val layoutManager = parent.layoutManager as? GridLayoutManager ?: return
        if (state.itemCount == 0) return
        val spanCount = layoutManager.spanCount
        val lastRow = layoutManager.spanSizeLookup.getSpanGroupIndex(state.itemCount - 1, spanCount)
        val lineWidth = max(1, parent.dp(1)).toFloat()
        for (index in 0 until parent.childCount) {
            val child = parent.getChildAt(index) ?: continue
            val position = parent.getChildAdapterPosition(child)
            if (position == RecyclerView.NO_POSITION) continue

            val params = child.layoutParams as? GridLayoutManager.LayoutParams ?: continue
            if (params.spanSize < spanCount && params.spanIndex + params.spanSize < spanCount) {
                val edge = if (parent.layoutDirection == View.LAYOUT_DIRECTION_RTL) {
                    child.left.toFloat() - lineWidth
                } else {
                    child.right.toFloat()
                }
                canvas.drawRect(
                    edge,
                    child.top.toFloat(),
                    edge + lineWidth,
                    child.bottom.toFloat(),
                    paint
                )
            }
            if (layoutManager.spanSizeLookup.getSpanGroupIndex(position, spanCount) < lastRow) {
                canvas.drawRect(
                    child.left.toFloat(),
                    child.bottom.toFloat(),
                    child.right.toFloat(),
                    child.bottom + lineWidth,
                    paint
                )
            }
        }
    }
}
