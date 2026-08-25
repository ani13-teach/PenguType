/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.content.Context
import android.view.View
import android.view.ViewGroup
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.keyboard.CustomGestureView
import org.fcitx.fcitx5.android.input.keyboard.KeyAction.CommitAction
import org.fcitx.fcitx5.android.input.keyboard.KeyAction.FcitxKeyAction
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener.Source
import org.fcitx.fcitx5.android.input.keyboard.KeyDef
import org.fcitx.fcitx5.android.input.keyboard.KeyView
import org.fcitx.fcitx5.android.input.keyboard.TextKeyView
import org.fcitx.fcitx5.android.input.popup.PopupAction
import org.fcitx.fcitx5.android.input.popup.PopupActionListener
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
        popupActionListener: PopupActionListener
    ) {
        root.isEnabled = true
        root.mainText.text = item
        root.setOnClickListener {
            keyActionListener.onKeyAction(CommitAction(item), Source.Keyboard)
        }
        root.setOnLongClickListener longClick@{ view ->
            if (view !is KeyView) return@longClick false
            if (!popupOnKeyPress) view.updateBounds()
            popupActionListener.onPopupAction(
                PopupAction.ShowKeyboardAction(
                    view.id,
                    KeyDef.Popup.Keyboard.Preset(item, transformPunctuation = false),
                    view.bounds
                )
            )
            false
        }
        root.swipeEnabled = true
        root.onGestureListener = CustomGestureView.OnGestureListener { view, event ->
            val key = view as KeyView
            when (event.type) {
                CustomGestureView.GestureType.Down -> {
                    if (popupOnKeyPress) {
                        key.updateBounds()
                        popupActionListener.onPopupAction(
                            PopupAction.PreviewAction(key.id, item, key.bounds)
                        )
                    }
                    false
                }
                CustomGestureView.GestureType.Move -> {
                    val action = PopupAction.ChangeFocusAction(key.id, event.x, event.y)
                    popupActionListener.onPopupAction(action)
                    action.outResult
                }
                CustomGestureView.GestureType.Up -> {
                    val action = PopupAction.TriggerAction(key.id)
                    popupActionListener.onPopupAction(action)
                    val keyAction = action.outAction as? FcitxKeyAction
                    if (keyAction != null) {
                        keyActionListener.onKeyAction(CommitAction(keyAction.act), Source.Keyboard)
                    }
                    popupActionListener.onPopupAction(PopupAction.DismissAction(key.id))
                    keyAction != null
                }
                CustomGestureView.GestureType.Cancel -> {
                    popupActionListener.onPopupAction(PopupAction.DismissAction(key.id))
                    false
                }
            }
        }
    }

    fun clear() {
        root.setOnClickListener(null)
        root.setOnLongClickListener(null)
        root.swipeEnabled = false
        root.onGestureListener = null
    }

    companion object {
        private val popupOnKeyPress by org.fcitx.fcitx5.android.data.prefs.AppPrefs
            .getInstance().keyboard.popupOnKeyPress
    }
}
