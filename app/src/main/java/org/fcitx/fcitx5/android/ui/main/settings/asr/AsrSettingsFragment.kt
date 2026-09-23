/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.ui.main.settings.asr

import android.Manifest
import android.content.pm.PackageManager
import android.os.Bundle
import android.text.InputType
import android.widget.EditText
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.StringRes
import androidx.appcompat.app.AlertDialog
import androidx.core.content.ContextCompat
import androidx.preference.ListPreference
import androidx.preference.Preference
import androidx.preference.PreferenceCategory
import androidx.preference.SwitchPreferenceCompat
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.asr.AsrSettings
import org.fcitx.fcitx5.android.asr.AudioRecorder
import org.fcitx.fcitx5.android.ui.common.PaddingPreferenceFragment
import org.fcitx.fcitx5.android.ui.main.settings.DialogSeekBarPreference
import org.fcitx.fcitx5.android.ui.main.settings.SettingsRoute
import org.fcitx.fcitx5.android.utils.navigateWithAnim

class AsrSettingsFragment : PaddingPreferenceFragment() {
    private lateinit var providerPreference: ListPreference
    private lateinit var configurationCategory: PreferenceCategory
    private lateinit var modelPreference: Preference
    private lateinit var endpointPreference: Preference
    private lateinit var apiKeyPreference: Preference
    private lateinit var microphonePreference: Preference

    private val microphonePermission = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { updateMicrophoneSummary() }

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        val ctx = preferenceManager.context
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            addPreference(SwitchPreferenceCompat(ctx).apply {
                title = getString(R.string.asr_enable)
                summary = getString(R.string.asr_enable_summary)
                isIconSpaceReserved = false
                isChecked = AsrSettings.enabled(ctx)
                setOnPreferenceChangeListener { _, newValue ->
                    AsrSettings.setEnabled(ctx, newValue as Boolean)
                    true
                }
            })

            providerPreference = ListPreference(ctx).apply {
                key = "asr_provider"
                title = getString(R.string.asr_provider)
                dialogTitle = getString(R.string.asr_provider_select)
                entries = providerLabels()
                entryValues = AsrSettings.Provider.entries.map { it.name }.toTypedArray()
                value = AsrSettings.provider(ctx).name
                summaryProvider = ListPreference.SimpleSummaryProvider.getInstance()
                isPersistent = false
                isIconSpaceReserved = false
                setOnPreferenceChangeListener { _, newValue ->
                    AsrSettings.setProvider(ctx, AsrSettings.Provider.valueOf(newValue as String))
                    refreshProviderConfiguration()
                    true
                }
            }
            addPreference(providerPreference)

            configurationCategory = PreferenceCategory(ctx).apply {
                isIconSpaceReserved = false
            }
            addPreference(configurationCategory)

            modelPreference = Preference(ctx).apply {
                title = getString(R.string.asr_model)
                isSelectable = false
                isIconSpaceReserved = false
            }
            addPreference(modelPreference)

            endpointPreference = Preference(ctx).apply {
                title = getString(R.string.asr_endpoint)
                isSelectable = false
                isIconSpaceReserved = false
            }
            addPreference(endpointPreference)

            apiKeyPreference = Preference(ctx).apply {
                title = getString(R.string.asr_api_key)
                isIconSpaceReserved = false
                setOnPreferenceClickListener {
                    showApiKeyDialog()
                    true
                }
            }
            addPreference(apiKeyPreference)

            addPreference(Preference(ctx).apply {
                title = getString(R.string.asr_language)
                summary = getString(R.string.asr_language_auto)
                isSelectable = false
                isIconSpaceReserved = false
            })

            microphonePreference = Preference(ctx).apply {
                title = getString(R.string.asr_microphone_permission)
                isIconSpaceReserved = false
                setOnPreferenceClickListener {
                    microphonePermission.launch(Manifest.permission.RECORD_AUDIO)
                    true
                }
            }
            addPreference(microphonePreference)

            // The category must be added to the screen before its children: a freshly built category
            // has no PreferenceManager yet, and adding a child would ask it for the next id.
            val retryCategory = PreferenceCategory(ctx).apply {
                title = getString(R.string.asr_retry)
                isIconSpaceReserved = false
            }
            addPreference(retryCategory)
            retryCategory.addPreference(
                retryPreference(
                    R.string.asr_retry_count,
                    R.string.asr_retry_count_message,
                    AsrSettings.retryCountKey,
                    AsrSettings.defaultRetryCount,
                    AsrSettings.minRetryCount,
                    AsrSettings.maxRetryCount,
                    "",
                )
            )
            retryCategory.addPreference(
                retryPreference(
                    R.string.asr_retry_interval,
                    R.string.asr_retry_interval_message,
                    AsrSettings.retryIntervalSecondsKey,
                    AsrSettings.defaultRetryIntervalSeconds,
                    AsrSettings.minRetryIntervalSeconds,
                    AsrSettings.maxRetryIntervalSeconds,
                    getString(R.string.asr_retry_seconds_unit),
                )
            )
            retryCategory.addPreference(
                retryPreference(
                    R.string.asr_attempt_timeout,
                    R.string.asr_attempt_timeout_message,
                    AsrSettings.attemptTimeoutSecondsKey,
                    AsrSettings.defaultAttemptTimeoutSeconds,
                    AsrSettings.minAttemptTimeoutSeconds,
                    AsrSettings.maxAttemptTimeoutSeconds,
                    getString(R.string.asr_retry_seconds_unit),
                )
            )
            retryCategory.addPreference(
                retryPreference(
                    R.string.asr_retry_total,
                    R.string.asr_retry_total_message,
                    AsrSettings.retryTotalSecondsKey,
                    AsrSettings.defaultRetryTotalSeconds,
                    AsrSettings.minRetryTotalSeconds,
                    AsrSettings.maxRetryTotalSeconds,
                    getString(R.string.asr_retry_seconds_unit),
                )
            )

            addPreference(PreferenceCategory(ctx).apply {
                title = getString(R.string.asr_data)
                isIconSpaceReserved = false
            })
            addPreference(Preference(ctx).apply {
                title = getString(R.string.asr_history)
                summary = getString(R.string.asr_history_summary)
                isIconSpaceReserved = false
                setOnPreferenceClickListener {
                    navigateWithAnim(SettingsRoute.AsrHistory)
                    true
                }
            })
            addPreference(Preference(ctx).apply {
                title = getString(R.string.asr_usage)
                summary = getString(R.string.asr_usage_summary, AudioRecorder.maxDurationMs / 1_000)
                isSelectable = false
                isIconSpaceReserved = false
            })
        }
        refreshProviderConfiguration()
        updateMicrophoneSummary()
    }

    override fun onResume() {
        super.onResume()
        if (::apiKeyPreference.isInitialized) refreshProviderConfiguration()
        if (::microphonePreference.isInitialized) updateMicrophoneSummary()
    }

    /** The retry knobs share one shape: a slider dialog that persists its own value. */
    private fun retryPreference(
        @StringRes title: Int,
        @StringRes message: Int,
        key: String,
        defaultValue: Int,
        min: Int,
        max: Int,
        unitLabel: String,
    ) = DialogSeekBarPreference(requireContext()).also { pref ->
        pref.key = key
        pref.isIconSpaceReserved = false
        pref.isSingleLineTitle = false
        pref.summaryProvider = DialogSeekBarPreference.SimpleSummaryProvider
        pref.setDefaultValue(defaultValue)
        pref.setTitle(title)
        pref.setDialogTitle(title)
        pref.dialogMessage = getString(message)
        pref.min = min
        pref.max = max
        pref.step = 1
        pref.unit = unitLabel
    }

    private fun providerLabels() = arrayOf(
        getString(R.string.asr_provider_mimo),
        getString(R.string.asr_provider_hunyuan),
    )

    private fun refreshProviderConfiguration() {
        val provider = AsrSettings.provider(requireContext())
        providerPreference.value = provider.name
        configurationCategory.title = getString(
            R.string.asr_provider_configuration,
            providerLabels()[provider.ordinal]
        )
        modelPreference.summary = provider.model
        endpointPreference.summary = getString(R.string.asr_endpoint_paygo)
        updateApiKeySummary()
    }

    private fun showApiKeyDialog() {
        val provider = AsrSettings.provider(requireContext())
        val input = EditText(requireContext()).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            setText(AsrSettings.apiKey(requireContext(), provider).orEmpty())
            setSelection(text.length)
            hint = getString(R.string.asr_api_key_hint, providerLabels()[provider.ordinal])
            setPadding(48, 8, 48, 8)
        }
        val dialog = AlertDialog.Builder(requireContext())
            .setTitle(R.string.asr_api_key)
            .setMessage(R.string.asr_api_key_dialog_message)
            .setView(input)
            .setNegativeButton(android.R.string.cancel, null)
            .setNeutralButton(R.string.clear, null)
            .setPositiveButton(R.string.save, null)
            .create()
        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val value = input.text.toString().trim()
                if (value.isEmpty()) {
                    input.error = getString(R.string.cannot_be_empty)
                } else {
                    AsrSettings.setApiKey(requireContext(), value, provider)
                    updateApiKeySummary()
                    dialog.dismiss()
                }
            }
            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener {
                AsrSettings.setApiKey(requireContext(), "", provider)
                updateApiKeySummary()
                dialog.dismiss()
            }
        }
        dialog.window?.setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE)
        dialog.show()
    }

    private fun updateApiKeySummary() {
        apiKeyPreference.summary = getString(
            if (AsrSettings.isConfigured(requireContext())) {
                R.string.asr_api_key_configured
            } else {
                R.string.asr_api_key_not_configured
            }
        )
    }

    private fun updateMicrophoneSummary() {
        val granted = ContextCompat.checkSelfPermission(
            requireContext(), Manifest.permission.RECORD_AUDIO
        ) == PackageManager.PERMISSION_GRANTED
        microphonePreference.summary = getString(
            if (granted) R.string.asr_permission_granted else R.string.asr_permission_not_granted
        )
        microphonePreference.isSelectable = !granted
    }
}
