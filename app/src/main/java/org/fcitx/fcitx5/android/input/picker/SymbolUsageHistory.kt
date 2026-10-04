/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.content.Context
import androidx.core.content.edit
import kotlinx.serialization.json.Json
import org.fcitx.fcitx5.android.FcitxApplication
import org.fcitx.fcitx5.android.data.RecentlyUsed
import timber.log.Timber

/** Persists pin/hidden membership and lifetime statistics separately from the visible ranking. */
class SymbolUsageHistory {

    private val sharedPreferences = runCatching {
        FcitxApplication.getInstance().directBootAwareContext
            .getSharedPreferences(RecentlyUsed.PREFERENCE_NAME, Context.MODE_PRIVATE)
    }.onFailure {
        Timber.w(it, "Symbol usage persistence is unavailable")
    }.getOrNull()

    private var state = load()

    val pinnedItems: List<String>
        get() = state.pinned

    fun automaticItems(limit: Int = SymbolCommonState.AutomaticLimit): List<String> =
        state.automaticItems(limit)

    fun isPinned(text: String): Boolean = text in state.pinned

    fun isHidden(text: String): Boolean = text in state.hidden

    fun insert(text: String) = update(state.recordUse(text))

    fun pin(text: String) = update(state.pin(text))

    fun unpin(text: String) = update(state.unpin(text))

    fun hide(text: String) = update(state.hide(text))

    fun restore(text: String) = update(state.restore(text))

    private fun load(): SymbolCommonState {
        val defaults = SymbolCommonState(pinned = PickerData.CommonSymbols)
        val preferences = sharedPreferences ?: return defaults
        val saved = preferences.getString(PreferenceKey, null)
        if (saved != null) {
            return runCatching { Json.decodeFromString<SymbolCommonState>(saved) }
                .onFailure { Timber.w(it, "Failed to read common symbol state") }
                .getOrDefault(defaults)
        }
        // Do not seed artificial clicks. Retain statistics available from older versions.
        val history = sequenceOf(LegacyHistoryKey, LegacySymbolKey).mapNotNull { key ->
            val raw = preferences.getString(key, null) ?: return@mapNotNull null
            runCatching { Json.decodeFromString<List<String>>(raw) }
                .onFailure { Timber.w(it, "Failed to migrate symbol history") }
                .getOrNull()
        }.firstOrNull().orEmpty()
        return SymbolCommonState.fromLegacy(history, PickerData.CommonSymbols).also { save(it) }
    }

    private fun update(newState: SymbolCommonState) {
        if (newState == state) return
        state = newState
        save(state)
    }

    private fun save(value: SymbolCommonState) {
        runCatching {
            sharedPreferences?.edit {
                putString(PreferenceKey, Json.encodeToString(value))
            }
        }.onFailure {
            Timber.w(it, "Failed to save common symbol state")
        }
    }

    private companion object {
        const val PreferenceKey = "symbol_common_state_v3"
        const val LegacyHistoryKey = "symbol_usage_history_v2"
        const val LegacySymbolKey = "Symbol"
    }
}
