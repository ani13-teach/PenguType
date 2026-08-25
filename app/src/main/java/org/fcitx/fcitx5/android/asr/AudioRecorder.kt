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
import androidx.core.content.ContextCompat
import java.io.ByteArrayOutputStream
import java.io.File
import kotlin.concurrent.thread

/** Captures 16 kHz mono PCM16 audio, which is the input format recommended by MiMo ASR. */
class AudioRecorder(private val context: Context) {
    companion object {
        const val sampleRate = 16_000
        private const val channelConfig = AudioFormat.CHANNEL_IN_MONO
        private const val encoding = AudioFormat.ENCODING_PCM_16BIT
        const val maxDurationMs = 180_000L
    }

    private var recorder: AudioRecord? = null
    private var worker: Thread? = null
    @Volatile private var recording = false
    private val output = ByteArrayOutputStream()
    private var startedAtMs = 0L

    val isRecording: Boolean
        get() = recording

    @SuppressLint("MissingPermission")
    fun start() {
        check(!recording) { "Recorder is already running" }
        check(ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
            "RECORD_AUDIO permission is not granted"
        }
        val minBuffer = AudioRecord.getMinBufferSize(sampleRate, channelConfig, encoding)
        check(minBuffer > 0) { "AudioRecord does not support 16 kHz mono PCM" }
        val bufferSize = maxOf(minBuffer * 2, 4096)
        val audioRecord = AudioRecord(
            MediaRecorder.AudioSource.VOICE_RECOGNITION,
            sampleRate,
            channelConfig,
            encoding,
            bufferSize
        )
        check(audioRecord.state == AudioRecord.STATE_INITIALIZED) { "Unable to initialize microphone" }
        output.reset()
        startedAtMs = System.currentTimeMillis()
        recorder = audioRecord
        recording = true
        audioRecord.startRecording()
        worker = thread(name = "MiMoAudioRecorder") {
            val buffer = ByteArray(bufferSize)
            try {
                while (recording && System.currentTimeMillis() - startedAtMs < maxDurationMs) {
                    val read = audioRecord.read(buffer, 0, buffer.size)
                    if (read > 0) output.write(buffer, 0, read)
                }
            } finally {
                recording = false
            }
        }
    }

    /** Stops capture and returns a complete WAV file, or null when no audio was received. */
    fun stop(): RecordedAudio? {
        val active = recorder ?: return null
        recording = false
        runCatching { active.stop() }
        worker?.join(1_000)
        worker = null
        recorder = null
        active.release()
        val pcm = output.toByteArray()
        output.reset()
        if (pcm.isEmpty()) return null

        val wav = WavEncoder.encodePcm16Mono(pcm, sampleRate)
        val file = File.createTempFile("mimo_asr_", ".wav", context.cacheDir)
        return try {
            file.writeBytes(wav)
            RecordedAudio(file, System.currentTimeMillis() - startedAtMs)
        } catch (error: Exception) {
            file.delete()
            throw error
        }
    }

    /** Stops capture without encoding or writing audio. Used when the user cancels recording. */
    fun discard() {
        val active = recorder
        recording = false
        if (active != null) {
            runCatching { active.stop() }
            runCatching { worker?.join(1_000) }
            runCatching { active.release() }
        }
        worker = null
        recorder = null
        output.reset()
    }

    fun cancel() {
        discard()
    }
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
