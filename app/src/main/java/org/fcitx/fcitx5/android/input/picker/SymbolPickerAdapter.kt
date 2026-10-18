/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.view.View
import android.view.ViewGroup
import android.widget.PopupMenu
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
) : RecyclerView.Adapter<SymbolPickerAdapter.SymbolViewHolder>() {

    class SymbolViewHolder(val ui: SymbolGridKeyUi) : RecyclerView.ViewHolder(ui.root)

    val categoryList: List<PickerData.Category> = listOf(PickerData.RecentlyUsedCategory) +
        categories.map { it.first }

    private val usageHistory = SymbolUsageHistory()
    private var currentCategory = 0
    private var currentItems: List<String> = emptyList()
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
        currentItems = if (index == 0) usageHistory.automaticItems() else {
            categories[index - 1].second.toList()
        }
        notifyDataSetChanged()
    }

    fun refreshCommonIfSelected() {
        if (currentCategory == 0) showCategory(0)
    }

    override fun getItemCount() = currentItems.size

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): SymbolViewHolder {
        val ui = SymbolGridKeyUi(parent.context, theme)
        ui.root.layoutParams = GridLayoutManager.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            (parent.width / SymbolPickerLayout.ColumnCount).coerceAtLeast(parent.context.dp(48))
        )
        return SymbolViewHolder(ui)
    }

    override fun onBindViewHolder(holder: SymbolViewHolder, position: Int) {
        if (popupAnchor === holder.itemView) dismissMenu()
        val text = currentItems[position]
        holder.ui.bind(text, keyActionListener) { showMenu(it, text) }
    }

    private fun showMenu(anchor: View, text: String) {
        dismissMenu()
        val popup = PopupMenu(anchor.context, anchor)
        val hidden = usageHistory.isHidden(text)
        popup.menu.item(
            if (hidden) R.string.symbol_picker_restore_automatic else R.string.symbol_picker_hide
        ) {
            dismissMenu()
            if (hidden) usageHistory.restore(text) else usageHistory.hide(text)
            refreshCommonIfSelected()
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

    fun dismissMenu() {
        popupMenu?.dismiss()
        popupMenu = null
        popupAnchor = null
    }

    override fun onViewRecycled(holder: SymbolViewHolder) {
        if (popupAnchor === holder.itemView) dismissMenu()
        holder.ui.clear()
        super.onViewRecycled(holder)
    }

    override fun onViewDetachedFromWindow(holder: SymbolViewHolder) {
        if (popupAnchor === holder.itemView) dismissMenu()
        super.onViewDetachedFromWindow(holder)
    }

    override fun onDetachedFromRecyclerView(recyclerView: RecyclerView) {
        dismissMenu()
        super.onDetachedFromRecyclerView(recyclerView)
    }
}
