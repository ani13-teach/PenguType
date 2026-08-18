/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.ui.main.settings.asr

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Bundle
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import androidx.lifecycle.lifecycleScope
import androidx.preference.Preference
import kotlinx.coroutines.launch
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.asr.AsrHistoryEntry
import org.fcitx.fcitx5.android.asr.AsrHistoryRepository
import org.fcitx.fcitx5.android.ui.common.PaddingPreferenceFragment
import java.text.DateFormat
import java.util.Date
import java.util.Locale

class AsrHistoryFragment : PaddingPreferenceFragment() {
    private val repository by lazy { AsrHistoryRepository(requireContext()) }

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        preferenceScreen = preferenceManager.createPreferenceScreen(preferenceManager.context)
        refresh()
    }

    override fun onResume() {
        super.onResume()
        refresh()
    }

    private fun refresh() {
        lifecycleScope.launch {
            val entries = repository.list()
            if (!isAdded) return@launch
            val ctx = preferenceManager.context
            preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
                if (entries.isNotEmpty()) {
                    addPreference(Preference(ctx).apply {
                        title = getString(R.string.asr_clear_history)
                        summary = resources.getQuantityString(
                            R.plurals.asr_history_count, entries.size, entries.size
                        )
                        isIconSpaceReserved = false
                        setOnPreferenceClickListener {
                            confirmClear()
                            true
                        }
                    })
                }
                if (entries.isEmpty()) {
                    addPreference(Preference(ctx).apply {
                        title = getString(R.string.asr_history_empty)
                        summary = getString(R.string.asr_history_privacy)
                        isSelectable = false
                        isIconSpaceReserved = false
                    })
                } else {
                    entries.forEach { entry -> addPreference(createEntryPreference(ctx, entry)) }
                }
            }
        }
    }

    private fun createEntryPreference(context: Context, entry: AsrHistoryEntry) = Preference(context).apply {
        title = entry.text
        val date = DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT, Locale.getDefault())
            .format(Date(entry.timestamp))
        summary = getString(R.string.asr_history_item_summary, date, entry.audioDurationMs / 1000f)
        isIconSpaceReserved = false
        setOnPreferenceClickListener {
            AlertDialog.Builder(requireContext())
                .setTitle(R.string.asr_history_item)
                .setMessage(entry.text)
                .setNegativeButton(android.R.string.cancel, null)
                .setNeutralButton(R.string.delete) { _, _ ->
                    lifecycleScope.launch {
                        repository.delete(entry.id)
                        refresh()
                    }
                }
                .setPositiveButton(R.string.asr_copy) { _, _ -> copy(entry.text) }
                .show()
            true
        }
    }

    private fun confirmClear() {
        AlertDialog.Builder(requireContext())
            .setTitle(R.string.asr_clear_history)
            .setMessage(R.string.asr_clear_history_confirm)
            .setNegativeButton(android.R.string.cancel, null)
            .setPositiveButton(R.string.clear) { _, _ ->
                lifecycleScope.launch {
                    repository.clear()
                    refresh()
                }
            }
            .show()
    }

    private fun copy(text: String) {
        val clipboard = requireContext().getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clipboard.setPrimaryClip(ClipData.newPlainText(getString(R.string.asr_history_item), text))
        Toast.makeText(requireContext(), R.string.asr_copied, Toast.LENGTH_SHORT).show()
    }
}
