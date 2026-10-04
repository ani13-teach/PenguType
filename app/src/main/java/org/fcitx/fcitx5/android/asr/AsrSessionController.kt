/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.os.SystemClock
import androidx.core.content.ContextCompat
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.fcitx.fcitx5.android.R

/** All state/editor callbacks run on the IME scope; recorder and socket callbacks only enqueue work. */
class AsrSessionController(
    private val context: Context,
    private val scope: CoroutineScope,
    private val onStateChanged: (State) -> Unit,
    private val onResult: (String, Long, Long) -> Unit,
    private val onError: (String) -> Unit,
    private val onStreamReady: () -> Boolean = { true },
    private val onPartial: (String) -> Unit = {},
    private val onSentence: (String) -> Boolean = { true },
    private val onStreamFinished: (String, Long, Long) -> Unit = { _, _, _ -> },
) {
    sealed interface State {
        data object Idle : State
        data class Recording(val startedAtMs: Long) : State
        data object Recognizing : State
        data object Connecting : State
        data class Streaming(val startedAtMs: Long, val preview: String = "") : State
        data class Finalizing(val preview: String = "") : State
        data class Error(val message: String) : State

        val isActive: Boolean get() = this !is Idle && this !is Error
        val isRecording: Boolean get() = this is Recording || this is Streaming
    }

    private val recorder = AudioRecorder(context)
    private val client = AsrClient(context)
    private var recognitionJob: Job? = null
    private var autoFinishJob: Job? = null
    private var errorResetJob: Job? = null
    private var deadlineJob: Job? = null
    private var audioSenderJob: Job? = null
    private var currentAudio: RecordedAudio? = null
    @Volatile private var recognitionGeneration = 0L
    private var selectedProvider = AsrSettings.Provider.MiMo
    private var streamClient: TencentRealtimeAsrClient? = null
    private var audioQueue: Channel<ByteArray>? = null
    private var streamStartedAt = 0L
    private var captureStartedAt = 0L
    private var finalizingStartedAt = 0L
    private var streamAudioDuration = 0L
    private var streamTranscript = RealtimeTranscript()

    var state: State = State.Idle
        private set

    fun start(): StartResult {
        if (state.isActive) return StartResult.Busy
        if (!AsrSettings.enabled(context)) return StartResult.Disabled
        val provider = AsrSettings.provider(context)
        if (!AsrSettings.isConfigured(context, provider)) return StartResult.ApiKeyMissing
        if (ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            return StartResult.PermissionMissing
        }
        errorResetJob?.cancel()
        errorResetJob = null
        selectedProvider = provider
        val generation = ++recognitionGeneration
        return try {
            if (provider == AsrSettings.Provider.TencentRealtime) {
                val credentials = AsrSettings.tencentCredentials(context) ?: return StartResult.ApiKeyMissing
                startRealtime(credentials, generation)
            } else {
                AsrForegroundService.start(context)
                recorder.start()
                updateState(State.Recording(System.currentTimeMillis()))
                scheduleAutoFinish()
            }
            StartResult.Started
        } catch (error: Exception) {
            fail(error.message ?: context.getString(R.string.asr_microphone_failed))
            StartResult.Failed
        }
    }

    private fun startRealtime(credentials: AsrSettings.TencentCredentials, generation: Long) {
        streamTranscript = RealtimeTranscript()
        streamAudioDuration = 0L
        captureStartedAt = 0L
        finalizingStartedAt = 0L
        streamStartedAt = SystemClock.elapsedRealtime()
        val realtime = TencentRealtimeAsrClient { event ->
            scope.launch {
                if (generation != recognitionGeneration || streamClient == null) return@launch
                try {
                    handleStreamEvent(event, generation)
                } catch (_: CancellationException) {
                    // Cancellation already owns cleanup.
                } catch (error: Exception) {
                    if (generation == recognitionGeneration) fail(error.message ?: context.getString(R.string.asr_error))
                }
            }
        }
        streamClient = realtime
        updateState(State.Connecting)
        deadlineJob = scope.launch {
            delay(connectionTimeoutMs)
            if (generation == recognitionGeneration && state is State.Connecting) {
                fail(context.getString(R.string.asr_realtime_connection_timeout))
            }
        }
        realtime.start(credentials)
    }

    private fun handleStreamEvent(event: TencentRealtimeAsrClient.Event, generation: Long) {
        when (event) {
            TencentRealtimeAsrClient.Event.Ready -> {
                if (state !is State.Connecting) return
                deadlineJob?.cancel()
                deadlineJob = null
                if (!onStreamReady()) {
                    if (generation == recognitionGeneration) fail(context.getString(R.string.asr_no_editor))
                    return
                }
                if (generation != recognitionGeneration) return
                val queue = Channel<ByteArray>(audioQueueCapacity)
                audioQueue = queue
                startAudioSender(queue, generation)
                AsrForegroundService.start(context)
                captureStartedAt = SystemClock.elapsedRealtime()
                recorder.startStreaming(onChunk = { chunk ->
                    if (generation == recognitionGeneration && queue.trySend(chunk).isFailure) {
                        scope.launch {
                            if (generation == recognitionGeneration) fail(context.getString(R.string.asr_audio_queue_full))
                        }
                    }
                }, onError = { _ ->
                    scope.launch {
                        if (generation == recognitionGeneration) fail(context.getString(R.string.asr_microphone_failed))
                    }
                })
                updateState(State.Streaming(System.currentTimeMillis()))
                scheduleAutoFinish()
            }
            is TencentRealtimeAsrClient.Event.Partial -> {
                if (state !is State.Streaming && state !is State.Finalizing) return
                onPartial(event.text)
                if (generation == recognitionGeneration) updatePreview(event.text)
            }
            is TencentRealtimeAsrClient.Event.SentenceFinal -> {
                if (state !is State.Streaming && state !is State.Finalizing) return
                // The protocol already deduplicates stable indices. Record only successfully
                // delivered sentences: the editor can cancel synchronously inside this callback.
                val submitted = streamTranscript.deliver(event.text) { onSentence(event.text) }
                if (generation != recognitionGeneration) return
                if (!submitted) {
                    cancel()
                    return
                }
                updatePreview("")
            }
            TencentRealtimeAsrClient.Event.Completed -> {
                releaseSession()
                updateState(State.Idle)
            }
            is TencentRealtimeAsrClient.Event.Failure -> fail(event.message)
        }
    }

    private fun startAudioSender(queue: Channel<ByteArray>, generation: Long) {
        audioSenderJob = scope.launch {
            // AudioRecord provides real-time samples. Also pace buffered frames after a scheduling
            // stall rather than uploading a burst that violates Tencent's real-time rate limit.
            var nextFrameAt = SystemClock.elapsedRealtime()
            try {
                for (frame in queue) {
                    val waitMs = nextFrameAt - SystemClock.elapsedRealtime()
                    if (waitMs > 0) delay(waitMs)
                    if (generation != recognitionGeneration) return@launch
                    val realtime = streamClient ?: return@launch
                    if (!realtime.sendAudio(frame)) {
                        fail(context.getString(R.string.asr_audio_queue_full))
                        return@launch
                    }
                    nextFrameAt = SystemClock.elapsedRealtime() + frame.size * 1_000L / (AudioRecorder.sampleRate * 2)
                }
                if (generation == recognitionGeneration && streamClient?.finish() != true) {
                    fail(context.getString(R.string.asr_error))
                }
            } catch (_: CancellationException) {
                // Explicit cancellation/terminal response closes the queue and socket.
            } catch (_: Exception) {
                if (generation == recognitionGeneration) fail(context.getString(R.string.asr_error))
            }
        }
    }

    private fun updatePreview(text: String) {
        when (val previous = state) {
            is State.Streaming -> updateState(previous.copy(preview = text))
            is State.Finalizing -> updateState(previous.copy(preview = text))
            else -> Unit
        }
    }

    private fun scheduleAutoFinish() {
        autoFinishJob = scope.launch {
            delay(AudioRecorder.maxDurationMs)
            finish()
        }
    }

    fun finish() {
        if (!state.isRecording) return
        autoFinishJob?.cancel()
        autoFinishJob = null
        if (state is State.Streaming) {
            finishRealtime()
            return
        }
        val generation = recognitionGeneration
        val provider = selectedProvider
        val recorderToken = recorder.sessionToken
        updateState(State.Recognizing)
        if (generation != recognitionGeneration) return
        // Keep the IO result visible to completion even when cancellation prevents withContext
        // from delivering its return value, so a just-created WAV never leaks.
        var savedAudio: RecordedAudio? = null
        val job = scope.launch {
            if (generation != recognitionGeneration) return@launch
            try {
                withContext(Dispatchers.IO) { savedAudio = recorder.stop(recorderToken) }
                if (generation != recognitionGeneration) return@launch
                AsrForegroundService.stop(context)
                val audio = savedAudio
                if (audio == null || audio.durationMs < minimumDurationMs) {
                    fail("Recording is too short")
                    return@launch
                }
                currentAudio = audio
                val requestStartedAt = SystemClock.elapsedRealtime()
                val text = client.recognize(audio, provider)
                if (generation != recognitionGeneration) return@launch
                onResult(text, audio.durationMs, SystemClock.elapsedRealtime() - requestStartedAt)
                if (generation == recognitionGeneration) updateState(State.Idle)
            } catch (_: CancellationException) {
                // cancel() restores state and completion deletes the recording.
            } catch (error: Exception) {
                if (generation == recognitionGeneration) fail(error.message ?: "Speech recognition failed")
            }
        }
        recognitionJob = job
        job.invokeOnCompletion {
            savedAudio?.delete()
            if (currentAudio === savedAudio) currentAudio = null
            if (recognitionJob === job) recognitionJob = null
        }
    }

    private fun finishRealtime() {
        val preview = (state as State.Streaming).preview
        val generation = recognitionGeneration
        val recorderToken = recorder.sessionToken
        finalizingStartedAt = SystemClock.elapsedRealtime()
        updateState(State.Finalizing(preview))
        if (generation != recognitionGeneration) return
        deadlineJob = scope.launch {
            delay(finalResponseTimeoutMs)
            if (generation == recognitionGeneration && state is State.Finalizing) {
                fail(context.getString(R.string.asr_realtime_final_timeout))
            }
        }
        recognitionJob = scope.launch {
            try {
                // Keep vendor read/join off the UI thread. Callbacks including the PCM tail
                // complete before the queue is closed and the sender sends the end message.
                val duration = withContext(Dispatchers.IO) { recorder.stopStreaming(recorderToken) }
                if (generation != recognitionGeneration) return@launch
                streamAudioDuration = duration
                AsrForegroundService.stop(context)
                audioQueue?.close()
            } catch (_: CancellationException) {
                // Session cleanup cancels the recorder without waiting on the UI thread.
            } catch (_: Exception) {
                if (generation == recognitionGeneration) fail(context.getString(R.string.asr_microphone_failed))
            }
        }
    }

    fun cancel() {
        errorResetJob?.cancel()
        errorResetJob = null
        releaseSession()
        updateState(State.Idle)
    }

    /** Invalidates first, so callbacks produced by stopping/cancelling cannot revive this session. */
    private fun releaseSession() {
        recognitionGeneration++
        autoFinishJob?.cancel()
        autoFinishJob = null
        deadlineJob?.cancel()
        deadlineJob = null
        audioQueue?.cancel()
        audioQueue = null
        audioSenderJob?.cancel()
        audioSenderJob = null
        recognitionJob?.cancel()
        recognitionJob = null
        currentAudio?.delete()
        currentAudio = null
        val realtime = streamClient
        streamClient = null
        if (realtime != null) {
            streamAudioDuration = maxOf(streamAudioDuration, recorder.capturedDurationMs)
        }
        recorder.cancel()
        AsrForegroundService.stop(context)
        realtime?.cancel()
        if (realtime != null) {
            val now = SystemClock.elapsedRealtime()
            val connectWait = if (captureStartedAt == 0L) now - streamStartedAt else captureStartedAt - streamStartedAt
            val finalWait = if (finalizingStartedAt == 0L) 0L else now - finalizingStartedAt
            val duration = streamAudioDuration
            val networkWait = (connectWait + finalWait).coerceAtLeast(0L)
            streamTranscript.finish { text -> onStreamFinished(text, duration, networkWait) }
        }
    }

    private fun fail(message: String) {
        errorResetJob?.cancel()
        releaseSession()
        val errorState = State.Error(message)
        updateState(errorState)
        onError(message)
        errorResetJob = scope.launch {
            delay(errorDisplayMs)
            if (state === errorState) updateState(State.Idle)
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
        private const val connectionTimeoutMs = 10_000L
        private const val finalResponseTimeoutMs = 20_000L
        private const val audioQueueCapacity = 5
    }
}
