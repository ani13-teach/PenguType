/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

/** Owned, even-length, little-endian PCM16 mono samples. Never persisted to disk. */
data class RecordedAudio(val pcm: ByteArray, val durationMs: Long, val stopDurationMs: Long = 0L)

internal enum class AsrAudioFormat(val wireName: String, val mimeType: String) {
    Mp3("mp3", "audio/mpeg"),
    Wav("wav", "audio/wav"),
}

internal data class EncodedAsrAudio(val bytes: ByteArray, val format: AsrAudioFormat)

object WavEncoder {
    fun encodePcm16Mono(pcm: ByteArray, sampleRate: Int): ByteArray {
        require(sampleRate > 0 && pcm.size % 2 == 0) { "Invalid PCM16 audio" }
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
