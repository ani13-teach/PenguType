/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.content.Context
import android.view.ViewGroup
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener
import org.fcitx.fcitx5.android.input.popup.PopupActionListener
import splitties.dimensions.dp

class SymbolPickerAdapter(
    private val theme: Theme,
    private val keyActionListener: KeyActionListener,
    private val popupActionListener: PopupActionListener,
    private val categories: List<Pair<PickerData.Category, Array<String>>>
) : RecyclerView.Adapter<SymbolPickerAdapter.ViewHolder>() {

    class ViewHolder(val ui: SymbolGridKeyUi) : RecyclerView.ViewHolder(ui.root)

    private val recentlyUsed = SymbolUsageHistory(RecentHistoryLimit)
    private var currentCategory = 0
    private var currentItems: List<String> = emptyList()

    init {
        showCategory(0)
    }

    val categoryList: List<PickerData.Category> = listOf(PickerData.RecentlyUsedCategory) +
        categories.map { it.first }

    fun insertRecent(text: String) {
        recentlyUsed.insert(text)
        if (currentCategory == 0) {
            updateItems(commonItems())
        }
    }

    fun showCategory(index: Int) {
        check(index in categoryList.indices) { "Unknown symbol category: $index" }
        currentCategory = index
        updateItems(if (index == 0) commonItems() else categories[index - 1].second.asList())
    }

    private fun commonItems(): List<String> =
        SymbolUsageOrder.build(recentlyUsed.items, PickerData.CommonSymbols)

    private fun updateItems(items: List<String>) {
        currentItems = items
        notifyDataSetChanged()
    }

    override fun getItemCount() = currentItems.size

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): ViewHolder {
        val ui = SymbolGridKeyUi(parent.context, theme)
        ui.root.layoutParams = GridLayoutManager.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            (parent.width / SymbolPickerLayout.ColumnCount).coerceAtLeast(parent.context.dp(48))
        )
        return ViewHolder(ui)
    }

    override fun onBindViewHolder(holder: ViewHolder, position: Int) {
        holder.ui.bind(currentItems[position], keyActionListener, popupActionListener)
    }

    override fun onViewRecycled(holder: ViewHolder) {
        holder.ui.clear()
        super.onViewRecycled(holder)
    }

    companion object {
        const val RecentHistoryLimit = 100
    }
}
