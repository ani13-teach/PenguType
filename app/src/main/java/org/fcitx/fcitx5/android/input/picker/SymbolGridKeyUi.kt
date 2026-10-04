/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.content.Context
import android.view.View
import android.view.ViewGroup
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.keyboard.KeyAction.CommitAction
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener.Source
import org.fcitx.fcitx5.android.input.keyboard.KeyDef
import org.fcitx.fcitx5.android.input.keyboard.TextKeyView
import splitties.views.dsl.core.matchParent

class SymbolGridKeyUi(
    context: Context,
    theme: Theme
) {

    private val appearance = KeyDef.Appearance.Text(
        displayText = "",
        textSize = 23f,
        border = KeyDef.Appearance.Border.Off
    )

    val root = TextKeyView(context, theme, appearance).apply {
        id = View.generateViewId()
        layoutParams = ViewGroup.LayoutParams(matchParent, matchParent)
    }

    fun bind(
        item: String,
        keyActionListener: KeyActionListener,
        onLongClick: (View) -> Unit
    ) {
        root.isEnabled = true
        root.mainText.text = item
        root.setOnClickListener {
            keyActionListener.onKeyAction(CommitAction(item), Source.Keyboard)
        }
        root.setOnLongClickListener {
            onLongClick(it)
            true
        }
    }

    fun clear() {
        root.setOnClickListener(null)
        root.setOnLongClickListener(null)
        root.isClickable = false
        root.isLongClickable = false
    }
}
