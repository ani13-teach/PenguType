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

    private val sharedPreferences = runCatching {
        FcitxApplication.getInstance().directBootAwareContext
            .getSharedPreferences(RecentlyUsed.PREFERENCE_NAME, Context.MODE_PRIVATE)
    }.onFailure {
        Timber.w(it, "Symbol usage persistence is unavailable")
    }.getOrNull()

    private val history = load().toMutableList()

    val items: List<String>
        get() = history.toList()

    fun insert(item: String) {
        history.add(item)
        trimToLimit()
        save()
    }

    private fun load(): List<String> {
        val preferences = sharedPreferences ?: return SimulatedInitialHistory.takeLast(limit)
        return runCatching {
            val rawValue = preferences.getString(PreferenceKey, null)
            val loaded = when {
                rawValue != null -> decode(rawValue, PreferenceKey)
                else -> migrateLegacyRecentItems()
            }
            loaded.ifEmpty {
                SimulatedInitialHistory.takeLast(limit).also { saveInitialHistory(it) }
            }
        }.onFailure {
            Timber.w(it, "Failed to initialize symbol usage history")
        }.getOrElse {
            SimulatedInitialHistory.takeLast(limit)
        }
    }

    private fun migrateLegacyRecentItems(): List<String> {
        val preferences = sharedPreferences ?: return emptyList()
        val rawValue = preferences.getString(LegacySymbolKey, "") ?: ""
        if (rawValue.isEmpty()) return emptyList()
        // Legacy entries preserve recency but not frequency.
        val migrated = decode(rawValue, LegacySymbolKey).takeLast(limit)
        if (migrated.isNotEmpty()) saveInitialHistory(migrated)
        return migrated
    }

    private fun decode(rawValue: String, key: String): List<String> {
        return try {
            Json.decodeFromString<List<String>>(rawValue)
                .filter { it.isNotEmpty() }
                .takeLast(limit)
        } catch (error: Exception) {
            Timber.w(error, "Failed to read symbol usage history")
            runCatching { sharedPreferences?.edit { remove(key) } }
            emptyList()
        }
    }

    private fun saveInitialHistory(items: List<String>) {
        runCatching {
            sharedPreferences?.edit {
                putString(PreferenceKey, Json.encodeToString(items))
            }
        }.onFailure {
            Timber.w(it, "Failed to seed symbol usage history")
        }
    }

    private fun save() {
        runCatching {
            sharedPreferences?.edit {
                putString(PreferenceKey, Json.encodeToString(history))
            }
        }.onFailure {
            Timber.w(it, "Failed to save symbol usage history")
        }
    }

    private fun trimToLimit() {
        while (history.size > limit) history.removeAt(0)
    }

    private companion object {
        const val PreferenceKey = "symbol_usage_history_v2"
        const val LegacySymbolKey = "Symbol"

        // First-run signals exercise frequency and recency ordering before real presses exist.
        val SimulatedInitialHistory = listOf("@", "。", "、", "@", "。", "@")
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
