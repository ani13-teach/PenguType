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
import kotlinx.coroutines.delay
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
    private var autoFinishJob: Job? = null
    private var errorResetJob: Job? = null
    private var currentAudio: RecordedAudio? = null
    private var recognitionGeneration = 0L

    var state: State = State.Idle
        private set

    fun start(): StartResult {
        if (!AsrSettings.enabled(context)) return StartResult.Disabled
        if (!AsrSettings.isConfigured(context)) return StartResult.ApiKeyMissing
        if (ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            return StartResult.PermissionMissing
        }
        if (state !is State.Idle && state !is State.Error) return StartResult.Busy
        errorResetJob?.cancel()
        errorResetJob = null
        return try {
            AsrForegroundService.start(context)
            recorder.start()
            updateState(State.Recording(System.currentTimeMillis()))
            // Stop on our own once the recorder hits its limit, instead of leaving the user talking
            // into a microphone that is no longer capturing.
            autoFinishJob = scope.launch {
                delay(AudioRecorder.maxDurationMs)
                finish()
            }
            StartResult.Started
        } catch (error: Exception) {
            AsrForegroundService.stop(context)
            fail(error.message ?: "Unable to start voice input")
            StartResult.Failed
        }
    }

    fun finish() {
        autoFinishJob?.cancel()
        autoFinishJob = null
        if (state !is State.Recording) return
        val audio = try {
            recorder.stop()
        } catch (error: Exception) {
            AsrForegroundService.stop(context)
            fail(error.message ?: "Unable to save recording")
            return
        }
        AsrForegroundService.stop(context)
        if (audio == null || audio.durationMs < minimumDurationMs) {
            audio?.delete()
            fail("Recording is too short")
            return
        }

        // Keep one immutable local WAV for all retries; the completion handler deletes it even
        // when the parent scope is already cancelled and the coroutine body never starts.
        recognitionJob?.cancel()
        val generation = ++recognitionGeneration
        currentAudio = audio
        try {
            updateState(State.Recognizing)
        } catch (error: Exception) {
            currentAudio = null
            audio.delete()
            state = State.Idle
            runCatching { onStateChanged(State.Idle) }
            onError(error.message ?: "Unable to start speech recognition")
            return
        }

        val job = scope.launch {
            val requestStartedAt = System.currentTimeMillis()
            try {
                val text = client.recognize(audio)
                if (generation != recognitionGeneration) return@launch
                val requestDuration = System.currentTimeMillis() - requestStartedAt
                onResult(text, audio.durationMs, requestDuration)
                updateState(State.Idle)
            } catch (_: CancellationException) {
                // User cancelled recognition; cancel() has already restored the idle state.
            } catch (error: Exception) {
                if (generation == recognitionGeneration) {
                    fail(error.message ?: "Speech recognition failed")
                }
            }
        }
        recognitionJob = job
        job.invokeOnCompletion {
            audio.delete()
            if (currentAudio === audio) currentAudio = null
            if (recognitionJob === job) recognitionJob = null
        }
    }

    fun cancel() {
        recognitionGeneration++
        autoFinishJob?.cancel()
        autoFinishJob = null
        errorResetJob?.cancel()
        errorResetJob = null
        if (state is State.Recording) {
            recorder.cancel()
            AsrForegroundService.stop(context)
        }
        val job = recognitionJob
        recognitionJob = null
        job?.cancel()
        currentAudio?.delete()
        currentAudio = null
        updateState(State.Idle)
    }

    private fun fail(message: String) {
        // Keep the final error visible inside the keyboard because some Android variants suppress
        // Toasts from background IMEs. Retry attempts never call this method.
        errorResetJob?.cancel()
        val errorState = State.Error(message)
        updateState(errorState)
        onError(message)
        val job = scope.launch {
            delay(errorDisplayMs)
            if (state === errorState) updateState(State.Idle)
        }
        errorResetJob = job
        job.invokeOnCompletion {
            if (errorResetJob === job) errorResetJob = null
        }
    }

    private fun updateState(next: State) {
        state = next
        onStateChanged(next)
    }

    enum class StartResult { Started, Disabled, ApiKeyMissing, PermissionMissing, Busy, Failed }

    companion object {
        private const val minimumDurationMs = 250L
        private const val errorDisplayMs = 3_000L
    }
}
