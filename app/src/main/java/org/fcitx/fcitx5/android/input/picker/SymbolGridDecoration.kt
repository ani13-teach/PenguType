/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.graphics.Canvas
import android.graphics.Paint
import android.view.View
import androidx.annotation.ColorInt
import androidx.recyclerview.widget.RecyclerView
import splitties.dimensions.dp
import kotlin.math.max

/** Draws the flat cell separators used by the vertically scrolling symbol grid. */
class SymbolGridDecoration(
    private val columnCount: Int,
    @ColorInt dividerColor: Int
) : RecyclerView.ItemDecoration() {

    private val paint = Paint().apply { color = dividerColor }

    override fun onDraw(canvas: Canvas, parent: RecyclerView, state: RecyclerView.State) {
        val lineWidth = max(1, parent.dp(1)).toFloat()
        for (index in 0 until parent.childCount) {
            val child = parent.getChildAt(index) ?: continue
            val position = parent.getChildAdapterPosition(child)
            if (position == RecyclerView.NO_POSITION) continue

            if ((position + 1) % columnCount != 0) {
                canvas.drawRect(
                    child.right.toFloat(),
                    child.top.toFloat(),
                    child.right + lineWidth,
                    child.bottom.toFloat(),
                    paint
                )
            }
            if (position + columnCount < state.itemCount) {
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
