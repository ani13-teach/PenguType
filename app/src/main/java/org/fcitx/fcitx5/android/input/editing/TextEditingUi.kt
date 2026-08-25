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
import splitties.views.dsl.constraintlayout.above
import splitties.views.dsl.constraintlayout.below
import splitties.views.dsl.constraintlayout.bottomOfParent
import splitties.views.dsl.constraintlayout.constraintLayout
import splitties.views.dsl.constraintlayout.leftOfParent
import splitties.views.dsl.constraintlayout.leftToRightOf
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.matchConstraints
import splitties.views.dsl.constraintlayout.rightOfParent
import splitties.views.dsl.constraintlayout.rightToLeftOf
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
        // Four equal-height rows. Buttons use parent-relative positions so the layout
        // remains stable on narrow screens and in landscape orientation.
        add(upButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.22f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.365f
            verticalBias = 0.125f
        })
        add(backspaceButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.22f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.83f
            verticalBias = 0.125f
        })
        add(leftButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.18f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.13f
            verticalBias = 0.375f
        })
        add(selectButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.22f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.365f
            verticalBias = 0.375f
        })
        add(rightButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.18f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.59f
            verticalBias = 0.375f
        })
        add(cutButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.22f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.83f
            verticalBias = 0.375f
        })
        add(downButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.22f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.365f
            verticalBias = 0.625f
        })
        add(pasteButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.22f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.83f
            verticalBias = 0.625f
        })
        add(homeButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.16f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.08f
            verticalBias = 0.875f
        })
        add(endButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.16f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.26f
            verticalBias = 0.875f
        })
        add(selectAllButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.16f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.44f
            verticalBias = 0.875f
        })
        add(copyButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.16f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.62f
            verticalBias = 0.875f
        })
        add(enterButton, lParams(matchConstraints, matchConstraints) {
            topOfParent()
            bottomOfParent()
            leftOfParent()
            rightOfParent()
            matchConstraintPercentWidth = 0.22f
            matchConstraintPercentHeight = 0.25f
            horizontalBias = 0.83f
            verticalBias = 0.875f
        })
    }

    fun updateSelection(hasSelection: Boolean, userSelection: Boolean) {
        selectButton.isActivated = hasSelection || userSelection
    }
}
