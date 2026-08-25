/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.candidates.expanded

import android.content.Context
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.widget.LinearLayout
import android.widget.TextView
import androidx.annotation.StringRes
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.data.theme.Theme
import splitties.dimensions.dp

/** Three-mode header used by the pinyin expanded-candidate page. */
class CandidateModeBar(context: Context, private val theme: Theme) : LinearLayout(context) {

    enum class Mode { Frequency, Single, Handwriting }

    var onModeClick: ((Mode) -> Unit)? = null

    private val buttons = linkedMapOf<Mode, TextView>()

    init {
        visibility = GONE
        orientation = HORIZONTAL
        gravity = Gravity.CENTER
        setPadding(dp(4), dp(3), dp(4), dp(3))
        background = rounded(theme.altKeyBackgroundColor, 12f)

        addMode(Mode.Frequency, R.string.candidate_mode_frequency)
        addMode(Mode.Single, R.string.candidate_mode_single)
        addMode(Mode.Handwriting, R.string.candidate_mode_handwriting)
        setMode(Mode.Frequency)
    }

    private fun addMode(mode: Mode, @StringRes label: Int) {
        val button = TextView(context).apply {
            setText(label)
            textSize = 16f
            gravity = Gravity.CENTER
            isSingleLine = true
            setTextColor(theme.candidateTextColor)
            contentDescription = text
            setOnClickListener { onModeClick?.invoke(mode) }
        }
        buttons[mode] = button
        addView(button, LayoutParams(0, LayoutParams.MATCH_PARENT, 1f).apply {
            marginStart = dp(2)
            marginEnd = dp(2)
        })
    }

    fun setMode(mode: Mode) {
        buttons.forEach { (buttonMode, button) ->
            button.isSelected = buttonMode == mode
            button.background = if (buttonMode == mode) {
                rounded(theme.keyBackgroundColor, 10f)
            } else {
                rounded(Color.TRANSPARENT, 10f)
            }
        }
    }

    private fun rounded(color: Int, radiusDp: Float) = GradientDrawable().apply {
        shape = GradientDrawable.RECTANGLE
        cornerRadius = dp(radiusDp.toInt()).toFloat()
        setColor(color)
    }
}
