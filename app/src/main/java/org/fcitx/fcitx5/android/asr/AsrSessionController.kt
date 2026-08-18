/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import androidx.core.content.ContextCompat
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch

/** Coordinates one press-and-hold recognition session for the selected ASR provider. */
class AsrSessionController(
    private val context: Context,
    private val scope: CoroutineScope,
    private val onStateChanged: (State) -> Unit,
    private val onResult: (String, Long, Long) -> Unit,
    private val onError: (String) -> Unit,
) {
    sealed interface State {
        data object Idle : State
        data class Recording(val startedAtMs: Long) : State
        data object Recognizing : State
        data class Error(val message: String) : State
    }

    private val recorder = AudioRecorder(context)
    private val client = AsrClient(context)
    private var recognitionJob: Job? = null

    var state: State = State.Idle
        private set

    fun start(): StartResult {
        if (!AsrSettings.enabled(context)) return StartResult.Disabled
        if (!AsrSettings.isConfigured(context)) return StartResult.ApiKeyMissing
        if (ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            return StartResult.PermissionMissing
        }
        if (state !is State.Idle && state !is State.Error) return StartResult.Busy
        return try {
            AsrForegroundService.start(context)
            recorder.start()
            updateState(State.Recording(System.currentTimeMillis()))
            StartResult.Started
        } catch (error: Exception) {
            AsrForegroundService.stop(context)
            fail(error.message ?: "Unable to start voice input")
            StartResult.Failed
        }
    }

    fun finish() {
        if (state !is State.Recording) return
        val audio = recorder.stop()
        AsrForegroundService.stop(context)
        if (audio == null || audio.durationMs < minimumDurationMs) {
            fail("Recording is too short")
            return
        }
        updateState(State.Recognizing)
        recognitionJob?.cancel()
        recognitionJob = scope.launch {
            val requestStartedAt = System.currentTimeMillis()
            try {
                val text = client.recognize(audio)
                val requestDuration = System.currentTimeMillis() - requestStartedAt
                onResult(text, audio.durationMs, requestDuration)
                updateState(State.Idle)
            } catch (_: CancellationException) {
                // User cancelled recognition; cancel() has already restored the idle state.
            } catch (error: Exception) {
                fail(error.message ?: "Speech recognition failed")
            } finally {
                recognitionJob = null
            }
        }
    }

    fun cancel() {
        if (state is State.Recording) {
            recorder.cancel()
            AsrForegroundService.stop(context)
        }
        recognitionJob?.cancel()
        recognitionJob = null
        updateState(State.Idle)
    }

    private fun fail(message: String) {
        // Always leave the controller idle after an error so the next tap can start a new session.
        updateState(State.Error(message))
        onError(message)
        updateState(State.Idle)
    }

    private fun updateState(next: State) {
        state = next
        onStateChanged(next)
    }

    enum class StartResult { Started, Disabled, ApiKeyMissing, PermissionMissing, Busy, Failed }

    companion object {
        private const val minimumDurationMs = 250L
    }
}
