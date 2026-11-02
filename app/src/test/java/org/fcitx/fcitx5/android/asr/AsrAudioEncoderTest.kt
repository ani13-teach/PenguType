/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import de.sciss.jump3r.mp3.MP3Data
import de.sciss.jump3r.mp3.VBRTag
import de.sciss.jump3r.mpg.Common
import de.sciss.jump3r.mpg.Interface
import de.sciss.jump3r.mpg.MPGLib
import kotlinx.coroutines.CancellationException
import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.PI
import kotlin.math.sin
import kotlin.math.sqrt

class AsrAudioEncoderTest {
    @Test fun sixtySecondsProducesCompleteMono16kMp3FramesAt32kbps() {
        val pcm = sinePcm(60_000)
        val mp3 = Mp3AudioEncoder.encode(pcm)
        var offset = 0
        var frames = 0
        while (offset < mp3.size) {
            assertTrue("Truncated MP3 header", offset + 4 <= mp3.size)
            val header = ByteBuffer.wrap(mp3, offset, 4).int
            assertEquals(0x7ff, header ushr 21)
            assertEquals("MPEG-2", 2, header ushr 19 and 3)
            assertEquals("Layer III", 1, header ushr 17 and 3)
            assertEquals("32 kbps", 4, header ushr 12 and 15)
            assertEquals("16 kHz", 2, header ushr 10 and 3)
            assertEquals("Mono", 3, header ushr 6 and 3)
            offset += 72_000 * 32 / 16_000 + (header ushr 9 and 1)
            assertTrue("Truncated final MP3 frame", offset <= mp3.size)
            frames++
        }
        assertEquals(mp3.size, offset)
        val durationMs = frames * 576L * 1_000 / 16_000
        assertTrue("Lost samples or missing flush: $durationMs", durationMs in 60_000..60_200)
        assertTrue("Compression below 85%", mp3.size < pcm.size * 0.15)
        println("PCM bytes=${pcm.size} MP3 bytes=${mp3.size} frame duration ms=$durationMs")
    }

    @Test fun independentDecoderRecoversDurationAndSignedAmplitude() {
        val mp3 = Mp3AudioEncoder.encode(sinePcm(1_000))
        val decoder = MPGLib()
        val decoderInterface = Interface()
        val common = Common()
        decoder.setModules(decoderInterface, common)
        decoderInterface.setModules(VBRTag(), common)
        val state = decoder.hip_decode_init()
        val left = ShortArray(1_152)
        val right = ShortArray(1_152)
        val info = MP3Data()
        var samples = 0
        var energy = 0.0
        var min = 0
        var max = 0
        try {
            var count = decoder.hip_decode1_headers(state, mp3, mp3.size, left, right, info)
            var frames = 0
            while (count > 0 || frames == 0) {
                assertTrue(count >= 0)
                for (i in 0 until count) {
                    val value = left[i].toInt()
                    energy += value.toDouble() * value
                    min = minOf(min, value)
                    max = maxOf(max, value)
                }
                samples += count
                assertTrue("Decoder failed to drain", frames++ < 100)
                count = decoder.hip_decode1_headers(state, ByteArray(0), 0, left, right, info)
            }
            assertEquals(0, count)
            assertEquals(16_000, info.samplerate)
            assertEquals(1, info.stereo)
            assertTrue("Decoded duration: $samples samples", samples in 16_000..18_500)
            assertTrue("Signed samples lost", min < -5_000 && max > 5_000)
            val rms = sqrt(energy / samples)
            assertTrue("Unexpected decoded amplitude: $rms", rms in 5_000.0..12_000.0)
        } finally {
            decoder.hip_decode_exit(state)
        }
    }

    @Test fun failedCompressionFallsBackToValidWav() {
        var failure: String? = null
        val pcm = sinePcm(250)
        val encoded = AsrAudioEncoder(
            compress = { _, _ -> throw IllegalStateException("codec failure") },
            onFallback = { failure = it },
        ).encode(pcm)
        assertEquals("IllegalStateException", failure)
        assertEquals(AsrAudioFormat.Wav, encoded.format)
        assertEquals("RIFF", encoded.bytes.copyOfRange(0, 4).decodeToString())
        assertEquals("WAVE", encoded.bytes.copyOfRange(8, 12).decodeToString())
        val header = ByteBuffer.wrap(encoded.bytes).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(16_000, header.getInt(24))
        assertEquals(pcm.size, header.getInt(40))
        assertArrayEquals(pcm, encoded.bytes.copyOfRange(44, encoded.bytes.size))
    }

    @Test fun largerCompressedOutputUsesWav() {
        val pcm = sinePcm(250)
        val encoded = AsrAudioEncoder(compress = { _, _ -> ByteArray(pcm.size + 100) }).encode(pcm)
        assertEquals(AsrAudioFormat.Wav, encoded.format)
        assertEquals(pcm.size + 44, encoded.bytes.size)
    }

    @Test fun emptyCodecOutputFallsBackToWav() {
        assertEquals(AsrAudioFormat.Wav, AsrAudioEncoder(compress = { _, _ -> ByteArray(0) }).encode(sinePcm(250)).format)
    }

    @Test(expected = CancellationException::class)
    fun cancellationDuringCompressionDoesNotFallbackOrContinue() {
        AsrAudioEncoder(compress = { _, _ -> throw CancellationException("cancelled") },
            onFallback = { fail("Cancellation must not trigger WAV fallback") }).encode(sinePcm(250))
    }

    @Test(expected = CancellationException::class)
    fun realEncoderChecksCancellationBetweenChunks() {
        var checks = 0
        Mp3AudioEncoder.encode(sinePcm(5_000)) {
            if (++checks == 3) throw CancellationException("cancelled")
        }
    }

    @Test(expected = IllegalArgumentException::class)
    fun oddPcmIsRejected() { AsrAudioEncoder().encode(ByteArray(3)) }

    @Test(expected = IllegalArgumentException::class)
    fun emptyPcmIsRejected() { AsrAudioEncoder().encode(ByteArray(0)) }

    @Test fun shortAudioFlushesAndRepeatedCallsHaveIndependentState() {
        val pcm = sinePcm(250)
        val first = Mp3AudioEncoder.encode(pcm)
        assertTrue(first.isNotEmpty())
        assertArrayEquals(first, Mp3AudioEncoder.encode(pcm))
    }
}

internal fun sinePcm(durationMs: Int): ByteArray {
    val count = durationMs * 16
    return ByteArray(count * 2).also { pcm ->
        for (i in 0 until count) {
            val sample = (sin(2 * PI * 440 * i / 16_000) * 12_000).toInt()
            pcm[i * 2] = sample.toByte()
            pcm[i * 2 + 1] = (sample shr 8).toByte()
        }
    }
}
