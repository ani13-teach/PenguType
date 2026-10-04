/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.graphics.Typeface
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.PopupMenu
import android.widget.TextView
import androidx.annotation.StringRes
import androidx.core.view.ViewCompat
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener
import org.fcitx.fcitx5.android.utils.item
import splitties.dimensions.dp

class SymbolPickerAdapter(
    private val theme: Theme,
    private val keyActionListener: KeyActionListener,
    private val categories: List<Pair<PickerData.Category, Array<String>>>
) : RecyclerView.Adapter<RecyclerView.ViewHolder>() {

    private sealed class Item {
        data class Symbol(val text: String) : Item()
        data class Label(@StringRes val textRes: Int, val heading: Boolean) : Item()
    }

    private class SymbolViewHolder(val ui: SymbolGridKeyUi) : RecyclerView.ViewHolder(ui.root)
    private class LabelViewHolder(val label: TextView) : RecyclerView.ViewHolder(label)

    val categoryList: List<PickerData.Category> = listOf(PickerData.RecentlyUsedCategory) +
        categories.map { it.first }

    private val usageHistory = SymbolUsageHistory()
    private var currentCategory = 0
    private var currentItems: List<Item> = emptyList()
    private var popupMenu: PopupMenu? = null
    private var popupAnchor: View? = null

    init {
        showCategory(0)
    }

    fun insertRecent(text: String) {
        usageHistory.insert(text)
    }

    fun showCategory(index: Int) {
        check(index in categoryList.indices) { "Unknown symbol category: $index" }
        dismissMenu()
        currentCategory = index
        currentItems = if (index == 0) commonItems() else {
            categories[index - 1].second.map { Item.Symbol(it) }
        }
        notifyDataSetChanged()
    }

    fun refreshCommonIfSelected() {
        if (currentCategory == 0) showCategory(0)
    }

    private fun commonItems(): List<Item> {
        val pinned = usageHistory.pinnedItems.toList()
        val automatic = usageHistory.automaticItems()
        return buildList {
            add(Item.Label(R.string.symbol_picker_pinned, heading = true))
            pinned.forEach { add(Item.Symbol(it)) }
            add(Item.Label(R.string.symbol_picker_automatic, heading = true))
            if (automatic.isEmpty()) {
                add(Item.Label(R.string.symbol_picker_automatic_empty, heading = false))
            } else {
                automatic.forEach { add(Item.Symbol(it)) }
            }
        }
    }

    fun getSpanSize(position: Int): Int =
        if (currentItems.getOrNull(position) is Item.Label) SymbolPickerLayout.ColumnCount else 1

    override fun getItemCount() = currentItems.size

    override fun getItemViewType(position: Int): Int = when (val item = currentItems[position]) {
        is Item.Symbol -> SymbolType
        is Item.Label -> if (item.heading) HeadingType else EmptyType
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): RecyclerView.ViewHolder {
        if (viewType == SymbolType) {
            val ui = SymbolGridKeyUi(parent.context, theme)
            ui.root.layoutParams = GridLayoutManager.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                (parent.width / SymbolPickerLayout.ColumnCount).coerceAtLeast(parent.context.dp(48))
            )
            return SymbolViewHolder(ui)
        }
        val label = TextView(parent.context).apply {
            layoutParams = GridLayoutManager.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT
            )
            minHeight = parent.context.dp(40)
            gravity = Gravity.START or Gravity.CENTER_VERTICAL
            textSize = 14f
            setTextColor(theme.keyTextColor)
            setPadding(
                parent.context.dp(12), parent.context.dp(8),
                parent.context.dp(12), parent.context.dp(8)
            )
            if (viewType == HeadingType) typeface = Typeface.DEFAULT_BOLD
            isClickable = false
            isLongClickable = false
            isFocusable = false
            ViewCompat.setAccessibilityHeading(this, viewType == HeadingType)
        }
        return LabelViewHolder(label)
    }

    override fun onBindViewHolder(holder: RecyclerView.ViewHolder, position: Int) {
        if (popupAnchor === holder.itemView) dismissMenu()
        when (holder) {
            is SymbolViewHolder -> {
                val item = currentItems[position] as Item.Symbol
                holder.ui.bind(item.text, keyActionListener) { showMenu(it, item.text) }
            }
            is LabelViewHolder -> holder.label.setText((currentItems[position] as Item.Label).textRes)
        }
    }

    private fun showMenu(anchor: View, text: String) {
        dismissMenu()
        val popup = PopupMenu(anchor.context, anchor)
        val pinned = usageHistory.isPinned(text)
        popup.menu.item(if (pinned) R.string.unpin else R.string.pin) {
            manageSymbol {
                if (pinned) usageHistory.unpin(text) else usageHistory.pin(text)
            }
        }
        val hidden = usageHistory.isHidden(text)
        popup.menu.item(
            if (hidden) R.string.symbol_picker_restore_automatic else R.string.symbol_picker_hide
        ) {
            manageSymbol {
                if (hidden) usageHistory.restore(text) else usageHistory.hide(text)
            }
        }
        popup.setOnDismissListener {
            if (popupMenu === it) {
                popupMenu = null
                popupAnchor = null
            }
        }
        popupMenu = popup
        popupAnchor = anchor
        popup.show()
    }

    private fun manageSymbol(action: () -> Unit) {
        dismissMenu()
        action()
        refreshCommonIfSelected()
    }

    fun dismissMenu() {
        popupMenu?.dismiss()
        popupMenu = null
        popupAnchor = null
    }

    override fun onViewRecycled(holder: RecyclerView.ViewHolder) {
        if (popupAnchor === holder.itemView) dismissMenu()
        if (holder is SymbolViewHolder) holder.ui.clear()
        super.onViewRecycled(holder)
    }

    override fun onViewDetachedFromWindow(holder: RecyclerView.ViewHolder) {
        if (popupAnchor === holder.itemView) dismissMenu()
        super.onViewDetachedFromWindow(holder)
    }

    override fun onDetachedFromRecyclerView(recyclerView: RecyclerView) {
        dismissMenu()
        super.onDetachedFromRecyclerView(recyclerView)
    }

    private companion object {
        const val SymbolType = 0
        const val HeadingType = 1
        const val EmptyType = 2
    }
}
