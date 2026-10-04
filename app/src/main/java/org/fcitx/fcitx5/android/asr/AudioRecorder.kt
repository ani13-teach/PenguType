/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.media.audiofx.AcousticEchoCanceler
import android.media.audiofx.AudioEffect
import android.media.audiofx.NoiseSuppressor
import androidx.core.content.ContextCompat
import timber.log.Timber
import java.io.ByteArrayOutputStream
import java.io.File
import kotlin.concurrent.thread

/**
 * Microphone-only 16 kHz mono PCM16 capture. Device AEC/NS are best effort: they do not
 * guarantee removal of media played through a speaker and must be tested on the device.
 * Does not change playback, volume, communication mode or the system-selected input route.
 */
class AudioRecorder(private val context: Context) {
    companion object {
        const val sampleRate = 16_000
        private const val channelConfig = AudioFormat.CHANNEL_IN_MONO
        private const val encoding = AudioFormat.ENCODING_PCM_16BIT
        const val maxDurationMs = 60_000L
        private const val frameBytes = 6_400
        private const val stopTimeoutMs = 2_000L
        private const val maxPcmBytes = sampleRate * 2 * maxDurationMs / 1_000
    }

    private val stateLock = Any()
    private var session: Session? = null

    private class Session(
        val resources: CaptureResources,
        val onChunk: ((ByteArray) -> Unit)?,
        val onError: ((String) -> Unit)?
    ) {
        val callbackLock = Any()
        // Streaming sessions never allocate a whole-recording buffer.
        val output = if (onChunk == null) ByteArrayOutputStream() else null
        lateinit var worker: Thread
        @Volatile var recording = true
        @Volatile var stopRequested = false
        @Volatile var cancelled = false
        @Volatile var failure: IllegalStateException? = null
        val startedAtNanos = System.nanoTime()
        @Volatile var capturedBytes = 0L // Also read for cancelled-session history.
        var consumed = false // Protected by stateLock.
    }

    /** Serializes stop/release, including a stop racing with the worker's finally block. */
    private class CaptureResources(
        val recorder: AudioRecord,
        val aec: AcousticEchoCanceler?,
        val ns: NoiseSuppressor?
    ) {
        private var released = false
        private var stopped = false

        @Synchronized
        fun stop() {
            if (released || stopped) return
            recorder.stop()
            stopped = true
        }

        @Synchronized
        fun release() {
            if (released) return
            runCatching { stop() }
            runCatching { aec?.release() }
            runCatching { ns?.release() }
            runCatching { recorder.release() }
            released = true
        }
    }

    val isRecording: Boolean
        get() = synchronized(stateLock) { session?.recording == true }

    val capturedDurationMs: Long
        get() = synchronized(stateLock) { session?.let(::durationMs) ?: 0L }

    // Capture before dispatching a stop to IO: a cancelled old job must not stop a new recorder.
    internal val sessionToken: Any?
        get() = synchronized(stateLock) { session }

    fun start() = startSession(null, null)

    /**
     * Emits owned 6400-byte PCM frames, then an even-length tail on normal stop/limit.
     * Callbacks run on the capture thread and must return promptly (e.g. Channel.trySend).
     * No network wait belongs in a callback. Initialization errors throw as in [start];
     * capture/callback errors release resources and call onError once, without a tail.
     */
    fun startStreaming(onChunk: (ByteArray) -> Unit, onError: (String) -> Unit) =
        startSession(onChunk, onError)

    @SuppressLint("MissingPermission")
    private fun startSession(onChunk: ((ByteArray) -> Unit)?, onError: ((String) -> Unit)?) {
        synchronized(stateLock) {
            // cancel() from a callback cannot join itself. Reclaim that cancelled session
            // only after the worker is actually dead, so a later start can proceed safely.
            val previous = session
            if (previous != null && previous.cancelled && !previous.worker.isAlive) {
                if (!previous.consumed) previous.output?.reset()
                previous.consumed = true
                session = null
            }
            check(session == null) { "Previous recording must be stopped or discarded first" }
            check(ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
                "RECORD_AUDIO permission is not granted"
            }
            val minBuffer = AudioRecord.getMinBufferSize(sampleRate, channelConfig, encoding)
            check(minBuffer > 0) { "AudioRecord does not support 16 kHz mono PCM" }
            val bufferSize = maxOf(minBuffer * 2, frameBytes)
            val resources = createCaptureResources(bufferSize)
            try {
                resources.recorder.startRecording()
                check(resources.recorder.recordingState == AudioRecord.RECORDSTATE_RECORDING) {
                    "Unable to start microphone"
                }
                val active = Session(resources, onChunk, onError)
                active.worker = thread(start = false, name = "AsrAudioRecorder") { capture(active) }
                session = active
                try {
                    active.worker.start()
                } catch (error: Throwable) {
                    session = null
                    throw error
                }
            } catch (error: Throwable) {
                resources.release()
                throw error
            }
        }
    }

    @SuppressLint("MissingPermission")
    private fun createCaptureResources(bufferSize: Int): CaptureResources {
        val aecAvailable = runCatching { AcousticEchoCanceler.isAvailable() }.getOrDefault(false)
        val nsAvailable = runCatching { NoiseSuppressor.isAvailable() }.getOrDefault(false)
        // VOICE_RECOGNITION may bypass preprocessing. MIC permits device AEC/NS without
        // VOICE_COMMUNICATION or Bluetooth call routing. Preserve the chosen input route.
        val preferredSource = if (aecAvailable || nsAvailable) MediaRecorder.AudioSource.MIC
            else MediaRecorder.AudioSource.VOICE_RECOGNITION
        var source = preferredSource
        fun create(source: Int): AudioRecord {
            val record = AudioRecord(source, sampleRate, channelConfig, encoding, bufferSize)
            try {
                check(record.state == AudioRecord.STATE_INITIALIZED) { "Unable to initialize microphone" }
                return record
            } catch (error: Throwable) {
                runCatching { record.release() }
                throw error
            }
        }
        val record = try {
            create(source)
        } catch (error: Exception) {
            if (source != MediaRecorder.AudioSource.MIC) throw error
            source = MediaRecorder.AudioSource.VOICE_RECOGNITION
            create(source)
        }
        var aec: AcousticEchoCanceler? = null
        var ns: NoiseSuppressor? = null
        try {
            // Failed/unsupported processors fall back to the same microphone session.
            if (aecAvailable) aec = enableEffect { AcousticEchoCanceler.create(record.audioSessionId) }
            if (nsAvailable) ns = enableEffect { NoiseSuppressor.create(record.audioSessionId) }
            Timber.i("ASR microphone source=%d aecEnabled=%s nsEnabled=%s", source, aec != null, ns != null)
            return CaptureResources(record, aec, ns)
        } catch (error: Throwable) {
            runCatching { aec?.release() }
            runCatching { ns?.release() }
            runCatching { record.release() }
            throw error
        }
    }

    private fun <T : AudioEffect> enableEffect(create: () -> T?): T? {
        var effect: T? = null
        return try {
            effect = create()
            if (effect != null && effect.setEnabled(true) == AudioEffect.SUCCESS && effect.enabled) {
                effect
            } else {
                runCatching { effect?.release() }
                null
            }
        } catch (_: Exception) {
            runCatching { effect?.release() }
            null
        }
    }

    private fun capture(active: Session) {
        val assembler = active.onChunk?.let { callback ->
            PcmFrameAssembler(frameBytes) { chunk ->
                synchronized(active.callbackLock) {
                    if (!active.cancelled) callback(chunk)
                }
            }
        }
        try {
            // The native ring buffer may be larger, but one read should not wait for
            // multiple frames before handing the controller its first 200 ms chunk.
            val buffer = ByteArray(frameBytes)
            while (!active.stopRequested && active.capturedBytes < maxPcmBytes &&
                (System.nanoTime() - active.startedAtNanos) / 1_000_000 < maxDurationMs
            ) {
                val read = active.resources.recorder.read(buffer, 0, buffer.size)
                if (read <= 0 || read > buffer.size) {
                    // stop() can unblock a read with INVALID_OPERATION/zero. Other errors,
                    // especially DEAD_OBJECT, remain failures even during normal stop.
                    if (active.stopRequested && (read == 0 || read == AudioRecord.ERROR_INVALID_OPERATION)) break
                    active.failure = IllegalStateException("Microphone read failed ($read)")
                    break
                }
                val count = minOf(read.toLong(), maxPcmBytes - active.capturedBytes).toInt()
                synchronized(active.callbackLock) {
                    if (!active.cancelled) {
                        active.capturedBytes += count
                        if (assembler != null) assembler.append(buffer, 0, count)
                        else active.output!!.write(buffer, 0, count)
                    }
                }
            }
            synchronized(active.callbackLock) {
                if (active.cancelled || active.failure != null) assembler?.cancel()
                else assembler?.finish()
            }
        } catch (error: Exception) {
            active.failure = IllegalStateException("Microphone capture or audio callback failed", error)
            assembler?.cancel()
        } finally {
            active.recording = false
            active.resources.release()
        }
        val failure = active.failure
        if (failure != null) {
            synchronized(active.callbackLock) {
                if (!active.cancelled) {
                    // Do not log arbitrary callback exception messages or audio contents.
                    try {
                        active.onError?.invoke(failure.message ?: "Microphone capture failed")
                    } catch (_: Exception) {
                        // Original failure remains visible to stop()/stopStreaming().
                    }
                }
            }
        }
    }

    /** Stops capture and returns a complete WAV file, or null when no audio was received. */
    fun stop(expectedSession: Any? = sessionToken): RecordedAudio? {
        val active = finishSession(streaming = false, expectedSession) ?: return null
        val pcm = active.output!!.toByteArray().let { it.copyOf(it.size - it.size % 2) }
        active.output.reset()
        if (pcm.isEmpty()) return null
        val wav = WavEncoder.encodePcm16Mono(pcm, sampleRate)
        val file = File.createTempFile("mimo_asr_", ".wav", context.cacheDir)
        return try {
            file.writeBytes(wav)
            RecordedAudio(file, durationMs(active))
        } catch (error: Exception) {
            file.delete()
            throw error
        }
    }

    /**
     * Returns captured PCM duration, excluding time after capture ended. All chunk/error
     * callbacks have completed before return. Must not be called from a capture callback.
     */
    fun stopStreaming(expectedSession: Any? = sessionToken): Long =
        finishSession(streaming = true, expectedSession)?.let(::durationMs) ?: 0L

    private fun durationMs(active: Session): Long =
        (active.capturedBytes / 2) * 1_000 / sampleRate

    private fun finishSession(streaming: Boolean, expectedSession: Any?): Session? {
        val active = synchronized(stateLock) { session?.takeIf { it === expectedSession } } ?: return null
        check((active.onChunk != null) == streaming) { "Use the stop method for the current recording mode" }
        check(Thread.currentThread() !== active.worker) { "Cannot wait for capture from its callback" }
        requestStop(active, cancel = false)
        joinWorker(active)
        val consumed = synchronized(stateLock) {
            if (session === active) session = null
            if (active.consumed) true else {
                active.consumed = true
                false
            }
        }
        if (consumed || active.cancelled) return null
        active.failure?.let { throw it }
        return active
    }

    private fun requestStop(active: Session, cancel: Boolean) {
        synchronized(active.callbackLock) {
            if (cancel) active.cancelled = true
            active.stopRequested = true
            active.recording = false
        }
        try {
            active.resources.stop()
        } catch (error: Exception) {
            active.failure = IllegalStateException("Unable to stop microphone", error)
        }
    }

    private fun joinWorker(active: Session) {
        // Called on an IO dispatcher. Never restart/release a session whose vendor read is stuck.
        try {
            active.worker.join(stopTimeoutMs)
        } catch (error: InterruptedException) {
            synchronized(active.callbackLock) { active.cancelled = true }
            Thread.currentThread().interrupt()
            throw IllegalStateException("Microphone stop was interrupted", error)
        }
        if (active.worker.isAlive) {
            synchronized(active.callbackLock) { active.cancelled = true }
            throw IllegalStateException("Microphone did not stop in time")
        }
    }

    /** Disable callbacks immediately; the capture worker owns eventual release, without a UI join. */
    fun discard() {
        val active = synchronized(stateLock) { session } ?: return
        requestStop(active, cancel = true)
        // Keep the cancelled session reserved until its worker has exited. startSession reclaims
        // it only then; a stuck vendor read cannot race a new recorder or block the IME forever.
        if (active.worker.isAlive) return
        val dropOutput = synchronized(stateLock) {
            if (session === active) session = null
            if (active.consumed) false else {
                active.consumed = true
                true
            }
        }
        if (dropOutput) active.output?.reset()
    }

    fun cancel() = discard()
}

data class RecordedAudio(val file: File, val durationMs: Long) {
    fun delete() {
        file.delete()
    }
}

object WavEncoder {
    fun encodePcm16Mono(pcm: ByteArray, sampleRate: Int): ByteArray {
        val totalSize = 44 + pcm.size
        return ByteArray(totalSize).also { output ->
            fun putAscii(offset: Int, value: String) = value.encodeToByteArray().copyInto(output, offset)
            fun putInt(offset: Int, value: Int) {
                output[offset] = value.toByte()
                output[offset + 1] = (value shr 8).toByte()
                output[offset + 2] = (value shr 16).toByte()
                output[offset + 3] = (value shr 24).toByte()
            }
            fun putShort(offset: Int, value: Int) {
                output[offset] = value.toByte()
                output[offset + 1] = (value shr 8).toByte()
            }
            putAscii(0, "RIFF")
            putInt(4, totalSize - 8)
            putAscii(8, "WAVEfmt ")
            putInt(16, 16)
            putShort(20, 1)
            putShort(22, 1)
            putInt(24, sampleRate)
            putInt(28, sampleRate * 2)
            putShort(32, 2)
            putShort(34, 16)
            putAscii(36, "data")
            putInt(40, pcm.size)
            pcm.copyInto(output, 44)
        }
    }
}
