/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2021-2025 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input.editing

import android.content.Context
import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.data.InputFeedbacks
import org.fcitx.fcitx5.android.data.theme.Theme
import splitties.views.dsl.constraintlayout.bottomOfParent
import splitties.views.dsl.constraintlayout.constraintLayout
import splitties.views.dsl.constraintlayout.leftOfParent
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.matchConstraints
import splitties.views.dsl.constraintlayout.rightOfParent
import splitties.views.dsl.constraintlayout.topOfParent
import splitties.views.dsl.core.Ui
import splitties.views.dsl.core.add

class TextEditingUi(
    override val ctx: Context,
    private val theme: Theme,
    private val ripple: Boolean,
    private val border: Boolean,
    private val radius: Float
) : Ui {

    private fun textButton(@StringRes id: Int, altStyle: Boolean = false) =
        TextEditingButton(ctx, theme, ripple, border, radius, altStyle).apply {
            setText(id)
        }

    private fun iconButton(@DrawableRes icon: Int, altStyle: Boolean = false) =
        TextEditingButton(ctx, theme, ripple, border, radius, altStyle).apply {
            setIcon(icon)
        }

    val upButton = iconButton(R.drawable.ic_baseline_keyboard_arrow_up_24).apply {
        contentDescription = ctx.getString(R.string.move_cursor_up)
    }

    val rightButton = iconButton(R.drawable.ic_baseline_keyboard_arrow_right_24).apply {
        contentDescription = ctx.getString(R.string.move_cursor_right)
    }

    val downButton = iconButton(R.drawable.ic_baseline_keyboard_arrow_down_24).apply {
        contentDescription = ctx.getString(R.string.move_cursor_down)
    }

    val leftButton = iconButton(R.drawable.ic_baseline_keyboard_arrow_left_24).apply {
        contentDescription = ctx.getString(R.string.move_cursor_left)
    }

    val selectButton = textButton(R.string.select).apply {
        enableActivatedState()
    }

    val homeButton = iconButton(R.drawable.ic_baseline_first_page_24).apply {
        contentDescription = ctx.getString(R.string.move_cursor_to_start)
    }

    val endButton = iconButton(R.drawable.ic_baseline_last_page_24).apply {
        contentDescription = ctx.getString(R.string.move_cursor_to_end)
    }

    val selectAllButton = textButton(android.R.string.selectAll, altStyle = true)

    val cutButton = textButton(android.R.string.cut, altStyle = true)

    val pasteButton = textButton(android.R.string.paste, altStyle = true)

    val enterButton = iconButton(R.drawable.ic_baseline_keyboard_return_24, altStyle = true).apply {
        soundEffect = InputFeedbacks.SoundEffect.Return
        contentDescription = ctx.getString(R.string.enter)
    }

    val copyButton = textButton(android.R.string.copy, altStyle = true)

    val backspaceButton = iconButton(R.drawable.ic_baseline_backspace_24, altStyle = true).apply {
        soundEffect = InputFeedbacks.SoundEffect.Delete
        contentDescription = ctx.getString(R.string.backspace)
    }

    override val root = constraintLayout {
        val rowCount = 4

        fun addCell(button: TextEditingButton, row: Int, column: Int, columnCount: Int) {
            add(button, lParams(matchConstraints, matchConstraints) {
                topOfParent()
                bottomOfParent()
                leftOfParent()
                rightOfParent()
                matchConstraintPercentWidth = 1f / columnCount
                matchConstraintPercentHeight = 1f / rowCount
                horizontalBias = column.toFloat() / (columnCount - 1)
                verticalBias = row.toFloat() / (rowCount - 1)
            })
        }

        addCell(cutButton, row = 0, column = 0, columnCount = 4)
        addCell(upButton, row = 0, column = 1, columnCount = 4)
        addCell(enterButton, row = 0, column = 2, columnCount = 4)
        addCell(selectAllButton, row = 0, column = 3, columnCount = 4)

        addCell(leftButton, row = 1, column = 0, columnCount = 4)
        addCell(selectButton, row = 1, column = 1, columnCount = 4)
        addCell(rightButton, row = 1, column = 2, columnCount = 4)
        addCell(copyButton, row = 1, column = 3, columnCount = 4)

        addCell(downButton, row = 2, column = 1, columnCount = 4)
        addCell(pasteButton, row = 2, column = 3, columnCount = 4)

        addCell(homeButton, row = 3, column = 0, columnCount = 3)
        addCell(endButton, row = 3, column = 1, columnCount = 3)
        addCell(backspaceButton, row = 3, column = 2, columnCount = 3)
    }

    fun updateSelection(hasSelection: Boolean, userSelection: Boolean) {
        selectButton.isActivated = hasSelection || userSelection
    }
}
