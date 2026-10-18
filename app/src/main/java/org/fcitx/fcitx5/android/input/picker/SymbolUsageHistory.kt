/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.input.picker

import android.content.Context
import androidx.core.content.edit
import kotlinx.serialization.json.Json
import org.fcitx.fcitx5.android.FcitxApplication
import org.fcitx.fcitx5.android.data.RecentlyUsed
import org.fcitx.fcitx5.android.data.prefs.AppPrefs
import timber.log.Timber

/** Persists actual selections and decayed scores independently of the visible ranking. */
class SymbolUsageHistory {

    private val sharedPreferences = runCatching {
        FcitxApplication.getInstance().directBootAwareContext
            .getSharedPreferences(RecentlyUsed.PREFERENCE_NAME, Context.MODE_PRIVATE)
    }.onFailure {
        Timber.w(it, "Symbol usage persistence is unavailable")
    }.getOrNull()

    private var state = load()

    fun automaticItems(): List<String> {
        syncHalfLife()
        return state.automaticItems()
    }

    fun isHidden(text: String): Boolean = text in state.hidden

    fun insert(text: String) {
        syncHalfLife()
        update(state.recordUse(text))
    }

    fun hide(text: String) {
        syncHalfLife()
        update(state.hide(text))
    }

    fun restore(text: String) {
        syncHalfLife()
        update(state.restore(text))
    }

    fun setHalfLife(days: Int) {
        if (sharedPreferences != null) state = load()
        update(state.withHalfLife(days))
    }

    private fun syncHalfLife() {
        // Settings may have settled scores using another History instance.
        if (sharedPreferences != null) state = load()
        val days = AppPrefs.getInstance().keyboard.symbolHalfLifeDays.getValue()
        update(state.withHalfLife(days))
    }

    private fun load(): SymbolCommonState {
        val defaults = SymbolCommonState()
        val preferences = sharedPreferences ?: return defaults
        val saved = preferences.getString(PreferenceKey, null)
        if (saved != null) {
            return runCatching { Json.decodeFromString<SymbolCommonState>(saved) }
                .onFailure { Timber.w(it, "Failed to read common symbol state") }
                .getOrDefault(defaults)
        }
        val grouped = preferences.getString(GroupedPreferenceKey, null)
        if (grouped != null) {
            return runCatching { SymbolCommonState.fromGroupedJson(grouped) }
                .onFailure { Timber.w(it, "Failed to migrate grouped symbol state") }
                .getOrDefault(defaults).also { save(it) }
        }
        // No defaults or artificial clicks. Retain real selections from older versions.
        val history = sequenceOf(LegacyHistoryKey, LegacySymbolKey).mapNotNull { key ->
            val raw = preferences.getString(key, null) ?: return@mapNotNull null
            runCatching { Json.decodeFromString<List<String>>(raw) }
                .onFailure { Timber.w(it, "Failed to migrate symbol history") }
                .getOrNull()
        }.firstOrNull().orEmpty()
        return SymbolCommonState.fromLegacy(history).also { save(it) }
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
        const val PreferenceKey = "symbol_common_state_v4"
        const val GroupedPreferenceKey = "symbol_common_state_v3"
        const val LegacyHistoryKey = "symbol_usage_history_v2"
        const val LegacySymbolKey = "Symbol"
    }
}
