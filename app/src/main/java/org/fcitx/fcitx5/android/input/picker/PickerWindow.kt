/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2021-2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input.picker

import android.view.View
import androidx.core.content.ContextCompat
import androidx.transition.Transition
import androidx.viewpager2.widget.ViewPager2
import org.fcitx.fcitx5.android.data.theme.ThemeManager
import org.fcitx.fcitx5.android.input.broadcast.ReturnKeyDrawableComponent
import org.fcitx.fcitx5.android.input.dependency.theme
import org.fcitx.fcitx5.android.input.keyboard.CommonKeyActionListener
import org.fcitx.fcitx5.android.input.keyboard.KeyAction
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener
import org.fcitx.fcitx5.android.input.keyboard.KeyDef
import org.fcitx.fcitx5.android.input.keyboard.KeyboardWindow
import org.fcitx.fcitx5.android.input.popup.PopupAction
import org.fcitx.fcitx5.android.input.popup.PopupActionListener
import org.fcitx.fcitx5.android.input.popup.PopupComponent
import org.fcitx.fcitx5.android.input.wm.EssentialWindow
import org.fcitx.fcitx5.android.input.wm.InputWindow
import org.fcitx.fcitx5.android.input.wm.InputWindowManager
import org.mechdancer.dependency.manager.must

class PickerWindow(
    override val key: Key,
    private val data: List<Pair<PickerData.Category, Array<String>>>,
    private val density: PickerPageUi.Density,
    private val switchKey: KeyDef,
    private val popupPreview: Boolean = true,
    private val followKeyBorder: Boolean = true,
    private val policy: PickerPolicy = DefaultPickerPolicy()
) : InputWindow.ExtendedInputWindow<PickerWindow>(), EssentialWindow {

    enum class Key : EssentialWindow.Key {
        Symbol,
        Emoji,
        Emoticon
    }

    private val theme by manager.theme()
    private val windowManager: InputWindowManager by manager.must()
    private val commonKeyActionListener: CommonKeyActionListener by manager.must()
    private val popup: PopupComponent by manager.must()
    private val returnKeyDrawable: ReturnKeyDrawableComponent by manager.must()

    private lateinit var pickerLayout: PickerLayout
    private lateinit var pickerPagesAdapter: PickerPagesAdapter
    private lateinit var symbolLayout: SymbolPickerLayout
    private lateinit var symbolAdapter: SymbolPickerAdapter

    override fun enterAnimation(lastWindow: InputWindow): Transition? = null

    override fun exitAnimation(nextWindow: InputWindow): Transition? = null

    private val keyActionListener = KeyActionListener { action, source ->
        when (action) {
            is KeyAction.LayoutSwitchAction -> {
                (windowManager.getEssentialWindow(KeyboardWindow) as KeyboardWindow)
                    .switchLayout(action.act)
                ContextCompat.getMainExecutor(context).execute {
                    windowManager.attachWindow(KeyboardWindow)
                }
            }

            is KeyAction.FcitxKeyAction -> {
                commonKeyActionListener.listener.onKeyAction(
                    KeyAction.CommitAction(action.act), source
                )
            }

            else -> {
                if (action is KeyAction.CommitAction) {
                    if (key == Key.Symbol) symbolAdapter.insertRecent(action.text)
                    else pickerPagesAdapter.insertRecent(action.text)
                }
                commonKeyActionListener.listener.onKeyAction(action, source)
            }
        }
    }

    private val popupActionListener: PopupActionListener by lazy {
        PopupActionListener { action ->
            when (action) {
                is PopupAction.PreviewAction -> {
                    if (!popupPreview) return@PopupActionListener
                }
                is PopupAction.ShowKeyboardAction -> {
                    if (key != Key.Symbol) pickerLayout.pager.isUserInputEnabled = false
                }
                is PopupAction.DismissAction -> {
                    if (key != Key.Symbol) pickerLayout.pager.isUserInputEnabled = true
                }
                else -> Unit
            }
            popup.listener.onPopupAction(action)
        }
    }

    override fun onCreateView(): View = if (key == Key.Symbol) {
        createSymbolView()
    } else {
        createPagedView()
    }

    private fun createSymbolView(): View {
        val layout = SymbolPickerLayout(context, theme)
        val adapter = SymbolPickerAdapter(
            theme = theme,
            keyActionListener = keyActionListener,
            categories = data
        )
        layout.grid.adapter = adapter
        layout.onWindowVisibilityChange = { visible ->
            if (visible) adapter.refreshCommonIfSelected() else adapter.dismissMenu()
        }
        layout.tabsUi.apply {
            setTabs(adapter.categoryList)
            setOnTabClickListener { index ->
                adapter.showCategory(index)
                layout.grid.scrollToPosition(0)
                activateTab(index)
                popup.dismissAll()
            }
            activateTab(0)
        }
        symbolLayout = layout
        symbolAdapter = adapter
        return layout
    }

    private fun createPagedView(): View = PickerLayout(context, theme, switchKey).apply {
        pickerLayout = this
        val bordered = followKeyBorder && ThemeManager.prefs.keyBorder.getValue()
        pickerPagesAdapter = PickerPagesAdapter(
            theme, keyActionListener, popupActionListener, data,
            density, key.name, bordered, policy
        )
        tabsUi.apply {
            setTabs(pickerPagesAdapter.getCategoryList())
            setOnTabClickListener { index ->
                pager.setCurrentItem(pickerPagesAdapter.getRangeOfCategoryIndex(index).first, false)
            }
        }
        pager.apply {
            adapter = pickerPagesAdapter
            val range = pickerPagesAdapter.getRangeOfCategoryIndex(1)
            setCurrentItem(range.first, false)
            tabsUi.activateTab(1)
            paginationUi.updatePageCount(range.run { last - first + 1 })
            registerOnPageChangeCallback(object : ViewPager2.OnPageChangeCallback() {
                override fun onPageScrolled(position: Int, offset: Float, offsetPixels: Int) {
                    val pageRange = pickerPagesAdapter.getCategoryRangeOfPage(position)
                    paginationUi.updatePageCount(pageRange.run { last - first + 1 })
                    paginationUi.updateScrollProgress(position - pageRange.first, offset)
                }

                override fun onPageSelected(position: Int) {
                    tabsUi.activateTab(pickerPagesAdapter.getCategoryIndexOfPage(position))
                    popup.dismissAll()
                }
            })
        }
    }

    override fun onCreateBarExtension() = if (key == Key.Symbol) null else pickerLayout.tabsUi.root

    override fun onAttached() {
        if (key == Key.Symbol) {
            symbolAdapter.refreshCommonIfSelected()
            symbolLayout.embeddedKeyboard.keyActionListener = keyActionListener
        } else {
            pickerLayout.embeddedKeyboard.also {
                pickerPagesAdapter.refreshIfNeeded()
                if (it is PickerLayout.Keyboard) {
                    it.onReturnDrawableUpdate(returnKeyDrawable.resourceId)
                }
                it.keyActionListener = keyActionListener
            }
        }
    }

    override fun onDetached() {
        popup.dismissAll()
        if (key == Key.Symbol) {
            symbolAdapter.dismissMenu()
            symbolLayout.embeddedKeyboard.keyActionListener = null
        } else {
            pickerLayout.embeddedKeyboard.keyActionListener = null
        }
    }

    override val showTitle = false
}
