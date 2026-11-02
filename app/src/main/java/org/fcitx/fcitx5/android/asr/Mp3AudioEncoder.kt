/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import de.sciss.jump3r.mp3.BitStream
import de.sciss.jump3r.mp3.GainAnalysis
import de.sciss.jump3r.mp3.ID3Tag
import de.sciss.jump3r.mp3.Lame
import de.sciss.jump3r.mp3.MPEGMode
import de.sciss.jump3r.mp3.Presets
import de.sciss.jump3r.mp3.Quantize
import de.sciss.jump3r.mp3.QuantizePVT
import de.sciss.jump3r.mp3.Reservoir
import de.sciss.jump3r.mp3.Takehiro
import de.sciss.jump3r.mp3.VBRTag
import de.sciss.jump3r.mp3.VbrMode
import de.sciss.jump3r.mp3.Version
import de.sciss.jump3r.mpg.Common
import de.sciss.jump3r.mpg.Interface
import de.sciss.jump3r.mpg.MPGLib
import kotlinx.coroutines.CancellationException
import java.io.ByteArrayOutputStream

/**
 * Uses the codec core directly: Jump3r's desktop LameEncoder wrapper depends on javax.sound,
 * which Android does not provide. Every invocation owns its codec state.
 */
internal object Mp3AudioEncoder {
    const val sampleRate = 16_000
    const val bitrateKbps = 32
    private const val samplesPerChunk = 4_096

    fun encode(pcm: ByteArray, checkActive: () -> Unit = {}): ByteArray {
        require(pcm.isNotEmpty() && pcm.size % 2 == 0) { "Invalid PCM16 audio" }
        val lame = Lame()
        val gain = GainAnalysis()
        val bits = BitStream()
        val presets = Presets()
        val quantizePvt = QuantizePVT()
        val quantize = Quantize()
        val tag = VBRTag()
        val version = Version()
        val id3 = ID3Tag()
        val reservoir = Reservoir()
        val takehiro = Takehiro()
        val decoder = MPGLib()
        val decoderInterface = Interface()
        val common = Common()
        lame.setModules(gain, bits, presets, quantizePvt, quantize, tag, version, id3, decoder)
        bits.setModules(gain, decoder, version, tag)
        id3.setModules(bits, version)
        presets.setModules(lame)
        quantize.setModules(bits, reservoir, quantizePvt, takehiro)
        quantizePvt.setModules(takehiro, reservoir, lame.enc.psy)
        reservoir.setModules(bits)
        takehiro.setModules(quantizePvt)
        tag.setModules(lame, bits, version)
        decoder.setModules(decoderInterface, common)
        decoderInterface.setModules(tag, common)

        val flags = lame.lame_init()
        try {
            flags.num_channels = 1
            flags.in_samplerate = sampleRate
            flags.out_samplerate = sampleRate
            flags.num_samples = pcm.size / 2
            flags.mode = MPEGMode.MONO
            flags.brate = bitrateKbps
            flags.VBR = VbrMode.vbr_off
            flags.quality = 5
            // No seek-back metadata, ID3 tags or ReplayGain analysis is needed for ASR uploads.
            flags.bWriteVbrTag = false
            flags.write_id3tag_automatic = false
            flags.findReplayGain = false
            checkActive()
            check(lame.lame_init_params(flags) >= 0) { "Unable to initialize MP3 encoder" }
            val samples = IntArray(samplesPerChunk)
            // LAME requires at least 1.25 * sampleCount + 7200 output bytes, including flush.
            val buffer = ByteArray(samplesPerChunk * 5 / 4 + 7_200)
            val output = ByteArrayOutputStream(pcm.size / 8 + buffer.size)
            var offset = 0
            while (offset < pcm.size) {
                checkActive()
                val count = minOf(samples.size, (pcm.size - offset) / 2)
                for (i in 0 until count) {
                    val value = (pcm[offset].toInt() and 0xff) or (pcm[offset + 1].toInt() shl 8)
                    // The int API expects signed PCM scaled to the full 32-bit range.
                    samples[i] = value shl 16
                    offset += 2
                }
                val written = lame.lame_encode_buffer_int(flags, samples, samples, count, buffer, 0, buffer.size)
                check(written >= 0) { "MP3 encoding failed ($written)" }
                output.write(buffer, 0, written)
            }
            checkActive()
            val written = lame.lame_encode_flush(flags, buffer, 0, buffer.size)
            check(written >= 0) { "MP3 finalization failed ($written)" }
            output.write(buffer, 0, written)
            return output.toByteArray().also { check(it.isNotEmpty()) { "MP3 encoder returned no audio" } }
        } finally {
            lame.lame_close(flags)
        }
    }
}

internal class AsrAudioEncoder(
    private val compress: (ByteArray, () -> Unit) -> ByteArray = Mp3AudioEncoder::encode,
    private val onFallback: (String) -> Unit = {},
) {
    fun encode(pcm: ByteArray, checkActive: () -> Unit = {}): EncodedAsrAudio {
        require(pcm.isNotEmpty() && pcm.size % 2 == 0) { "Invalid PCM16 audio" }
        checkActive()
        val compressed = try {
            compress(pcm, checkActive).also { check(it.isNotEmpty()) { "MP3 encoder returned no audio" } }
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            checkActive()
            onFallback(error.javaClass.simpleName)
            null
        }
        checkActive()
        return if (compressed != null && compressed.size < pcm.size + 44) {
            EncodedAsrAudio(compressed, AsrAudioFormat.Mp3)
        } else {
            EncodedAsrAudio(WavEncoder.encodePcm16Mono(pcm, Mp3AudioEncoder.sampleRate), AsrAudioFormat.Wav)
        }
    }
}
