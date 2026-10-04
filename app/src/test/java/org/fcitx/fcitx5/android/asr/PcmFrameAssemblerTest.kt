/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PcmFrameAssemblerTest {
    @Test
    fun arbitraryReadsPreserveSampleBytesAndFrameOrder() {
        val input = ByteArray(19_207) { (it % 251).toByte() }
        val chunks = mutableListOf<ByteArray>()
        val assembler = PcmFrameAssembler { chunks.add(it) }
        val lengths = listOf(1, 6_398, 2, 1, 8_003, 4_802)
        var offset = 0
        lengths.forEach { length ->
            assembler.append(input, offset, length)
            offset += length
        }
        assertEquals(input.size, offset)
        assertEquals(listOf(6_400, 6_400, 6_400), chunks.map { it.size })
        assembler.finish()
        assertEquals(listOf(6_400, 6_400, 6_400, 6), chunks.map { it.size })
        assertArrayEquals(input.copyOf(19_206), concatenate(chunks))
    }

    @Test
    fun oneReadCanEmitSeveralIndependentFrames() {
        val chunks = mutableListOf<ByteArray>()
        val assembler = PcmFrameAssembler(4) { chunks.add(it) }
        val input = ByteArray(12) { it.toByte() }
        assembler.append(input)
        assembler.finish()
        assertEquals(listOf(4, 4, 4), chunks.map { it.size })
        assertArrayEquals(input, concatenate(chunks))
        input.fill(99)
        chunks[0][0] = 88
        assertArrayEquals(byteArrayOf(4, 5, 6, 7), chunks[1])
        assertArrayEquals(byteArrayOf(8, 9, 10, 11), chunks[2])
    }

    @Test
    fun oddReadBoundariesRejoinPcm16Samples() {
        val chunks = mutableListOf<ByteArray>()
        val assembler = PcmFrameAssembler(4) { chunks.add(it) }
        assembler.append(byteArrayOf(0, 1, 2))
        assembler.append(byteArrayOf(3, 4, 5))
        assembler.finish()
        assembler.finish()
        assertEquals(listOf(4, 2), chunks.map { it.size })
        assertArrayEquals(byteArrayOf(0, 1, 2, 3, 4, 5), concatenate(chunks))
    }

    @Test
    fun unmatchedByteAndEmptyReadDoNotCreateASample() {
        val chunks = mutableListOf<ByteArray>()
        val assembler = PcmFrameAssembler { chunks.add(it) }
        assembler.append(byteArrayOf())
        assembler.append(byteArrayOf(1))
        assembler.finish()
        assertTrue(chunks.isEmpty())
    }

    @Test
    fun cancelDropsTailAndFinishCannotReviveIt() {
        val chunks = mutableListOf<ByteArray>()
        val assembler = PcmFrameAssembler(4) { chunks.add(it) }
        assembler.append(byteArrayOf(0, 1, 2, 3, 4, 5))
        assembler.cancel()
        assembler.cancel()
        assembler.finish()
        assertEquals(1, chunks.size)
        assertArrayEquals(byteArrayOf(0, 1, 2, 3), chunks.single())
    }

    @Test
    fun offsetAndLengthOnlyConsumeTheRequestedRange() {
        val chunks = mutableListOf<ByteArray>()
        val assembler = PcmFrameAssembler(4) { chunks.add(it) }
        assembler.append(byteArrayOf(99, 0, 1, 2, 3, 88), 1, 4)
        assembler.finish()
        assertArrayEquals(byteArrayOf(0, 1, 2, 3), chunks.single())
    }

    @Test
    fun invalidRangesAreRejectedBeforeChangingPendingAudio() {
        val chunks = mutableListOf<ByteArray>()
        val assembler = PcmFrameAssembler(4) { chunks.add(it) }
        assembler.append(byteArrayOf(0, 1))
        expectIllegalArgument { assembler.append(byteArrayOf(2, 3), -1, 1) }
        expectIllegalArgument { assembler.append(byteArrayOf(2, 3), 0, -1) }
        expectIllegalArgument { assembler.append(byteArrayOf(2, 3), 1, 2) }
        expectIllegalArgument { assembler.append(byteArrayOf(2, 3), Int.MAX_VALUE, Int.MAX_VALUE) }
        assembler.append(byteArrayOf(2, 3))
        assertArrayEquals(byteArrayOf(0, 1, 2, 3), chunks.single())
    }

    @Test
    fun frameSizeMustBePositiveAndPcm16Aligned() {
        for (size in listOf(0, -2, 1, 3)) {
            expectIllegalArgument { PcmFrameAssembler(size) {} }
        }
    }

    @Test(expected = IllegalStateException::class)
    fun appendAfterFinishIsRejected() {
        val assembler = PcmFrameAssembler {}
        assembler.finish()
        assembler.append(byteArrayOf(0, 1))
    }

    @Test(expected = IllegalStateException::class)
    fun appendAfterCancelIsRejected() {
        val assembler = PcmFrameAssembler {}
        assembler.cancel()
        assembler.append(byteArrayOf(0, 1))
    }

    private fun concatenate(chunks: List<ByteArray>): ByteArray {
        val result = ByteArray(chunks.sumOf { it.size })
        var offset = 0
        chunks.forEach {
            it.copyInto(result, offset)
            offset += it.size
        }
        return result
    }

    private fun expectIllegalArgument(action: () -> Unit) {
        try {
            action()
            throw AssertionError("Expected IllegalArgumentException")
        } catch (_: IllegalArgumentException) {
        }
    }
}
