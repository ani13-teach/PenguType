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

/** Persists the exact order of the last [limit] symbols pressed in the symbol picker. */
class SymbolUsageHistory(private val limit: Int) {

    private val sharedPreferences = FcitxApplication.getInstance().directBootAwareContext
        .getSharedPreferences(RecentlyUsed.PREFERENCE_NAME, Context.MODE_PRIVATE)
    private val history = load().toMutableList()

    val items: List<String>
        get() = history.toList()

    fun insert(item: String) {
        history.add(item)
        while (history.size > limit) {
            history.removeAt(0)
        }
        save()
    }

    private fun load(): List<String> {
        val rawValue = sharedPreferences.getString(PreferenceKey, null)
        if (rawValue == null) {
            return migrateLegacyRecentItems()
        }
        return decode(rawValue, PreferenceKey)
    }

    private fun migrateLegacyRecentItems(): List<String> {
        val rawValue = sharedPreferences.getString(LegacySymbolKey, "") ?: ""
        if (rawValue.isEmpty()) return emptyList()
        // The legacy list was deduplicated and ordered from oldest to newest. It has no
        // count information, but preserves a useful first-run recency order after upgrade.
        val migrated = decode(rawValue, LegacySymbolKey)
        if (migrated.isNotEmpty()) {
            sharedPreferences.edit {
                putString(PreferenceKey, Json.encodeToString(migrated.takeLast(limit)))
            }
        }
        return migrated.takeLast(limit)
    }

    private fun decode(rawValue: String, key: String): List<String> {
        return try {
            Json.decodeFromString<List<String>>(rawValue).takeLast(limit)
        } catch (error: Exception) {
            Timber.w(error, "Failed to read symbol usage history")
            sharedPreferences.edit { remove(key) }
            emptyList()
        }
    }

    private fun save() {
        sharedPreferences.edit {
            putString(PreferenceKey, Json.encodeToString(history))
        }
    }

    private companion object {
        const val PreferenceKey = "symbol_usage_history_v2"
        const val LegacySymbolKey = "Symbol"
    }
}

object SymbolUsageOrder {
    /**
     * Sort by frequency in the bounded history, then last use, then the stable default order.
     * History is chronological: oldest first and newest last.
     */
    fun build(history: List<String>, fallback: List<String>): List<String> {
        val counts = history.groupingBy { it }.eachCount()
        val lastUse = history.withIndex().associate { (index, item) -> item to index }
        val fallbackOrder = fallback.withIndex().associate { (index, item) -> item to index }
        return LinkedHashSet<String>().apply {
            addAll(history)
            addAll(fallback)
        }.sortedWith(
            compareByDescending<String> { counts[it] ?: 0 }
                .thenByDescending { lastUse[it] ?: -1 }
                .thenBy { fallbackOrder[it] ?: Int.MAX_VALUE }
                .thenBy { it }
        )
    }
}
