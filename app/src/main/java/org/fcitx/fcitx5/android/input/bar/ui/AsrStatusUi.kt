/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input.bar.ui

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.text.TextUtils
import android.view.Gravity
import android.widget.ImageView
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.data.theme.Theme
import splitties.dimensions.dp
import splitties.views.dsl.constraintlayout.centerVertically
import splitties.views.dsl.constraintlayout.constraintLayout
import splitties.views.dsl.constraintlayout.endOfParent
import splitties.views.dsl.constraintlayout.endToStartOf
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.matchConstraints
import splitties.views.dsl.constraintlayout.startOfParent
import splitties.views.dsl.constraintlayout.topOfParent
import splitties.views.dsl.core.Ui
import splitties.views.dsl.core.add
import splitties.views.dsl.core.imageView
import splitties.views.dsl.core.textView
import splitties.views.dsl.core.wrapContent
import splitties.views.padding

class AsrStatusUi(override val ctx: Context, theme: Theme) : Ui {

    private val microphone = imageView {
        background = GradientDrawable().apply {
            shape = GradientDrawable.OVAL
            setColor(theme.genericActiveBackgroundColor)
        }
        imageTintList = ColorStateList.valueOf(Color.WHITE)
        setImageResource(R.drawable.ic_baseline_keyboard_voice_24)
        padding = ctx.dp(14)
        scaleType = ImageView.ScaleType.CENTER_INSIDE
        contentDescription = ctx.getString(R.string.asr_listening)
    }

    private val title = textView {
        setTextColor(theme.altKeyTextColor)
        textSize = 20f
        gravity = Gravity.CENTER
        setSingleLine()
    }

    private val hint = textView {
        setTextColor(theme.altKeyTextColor)
        textSize = 16f
        gravity = Gravity.CENTER
        setSingleLine()
        ellipsize = TextUtils.TruncateAt.END
    }

    override val root = constraintLayout {
        add(microphone, lParams(dp(56), dp(56)) {
            endOfParent(dp(16))
            centerVertically()
        })
        add(title, lParams(matchConstraints, wrapContent) {
            startOfParent(dp(16))
            endToStartOf(microphone, dp(12))
            topOfParent(dp(16))
        })
        add(hint, lParams(matchConstraints, wrapContent) {
            startOfParent(dp(16))
            endToStartOf(microphone, dp(12))
            topOfParent(dp(48))
        })
    }

    fun showRecording() {
        title.setText(R.string.asr_listening)
        hint.setText(R.string.asr_tap_to_finish)
        microphone.contentDescription = ctx.getString(R.string.asr_listening)
    }

    fun showConnecting() {
        title.setText(R.string.asr_connecting)
        hint.setText(R.string.asr_tap_to_cancel)
        microphone.contentDescription = ctx.getString(R.string.asr_connecting)
    }

    fun showStreaming(preview: String) {
        title.setText(R.string.asr_streaming)
        hint.text = preview.ifEmpty { ctx.getString(R.string.asr_tap_to_finish) }
        microphone.contentDescription = ctx.getString(R.string.asr_streaming)
    }

    fun showFinalizing(preview: String) {
        title.setText(R.string.asr_finalizing)
        hint.text = preview.ifEmpty { ctx.getString(R.string.asr_tap_to_cancel) }
        microphone.contentDescription = ctx.getString(R.string.asr_finalizing)
    }

    fun showRecognizing() {
        title.setText(R.string.asr_recognizing)
        hint.setText(R.string.asr_tap_to_cancel)
        microphone.contentDescription = ctx.getString(R.string.asr_recognizing)
    }

    fun showError(message: String) {
        title.setText(R.string.asr_error)
        hint.text = message
        microphone.contentDescription = ctx.getString(R.string.asr_error)
    }
}
