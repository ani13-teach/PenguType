/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

/**
 * Bounded PCM16 byte assembler. Reads may end between the two bytes of a sample.
 * Each callback owns its array; no previously emitted array is reused.
 * This class is confined to the recording thread, including [finish] and [cancel].
 */
class PcmFrameAssembler(
    private val frameBytes: Int = 6_400,
    private val onFrame: (ByteArray) -> Unit
) {
    init {
        require(frameBytes > 0 && frameBytes % 2 == 0) { "PCM16 frame size must be positive and even" }
    }

    private val pending = ByteArray(frameBytes)
    private var pendingSize = 0
    private var closed = false

    fun append(bytes: ByteArray, offset: Int = 0, length: Int = bytes.size - offset) {
        check(!closed) { "PCM assembler is closed" }
        require(offset >= 0 && length >= 0 && offset <= bytes.size - length) { "Invalid PCM range" }
        var position = offset
        var remaining = length
        while (remaining > 0) {
            val copied = minOf(remaining, frameBytes - pendingSize)
            bytes.copyInto(pending, pendingSize, position, position + copied)
            pendingSize += copied
            position += copied
            remaining -= copied
            if (pendingSize == frameBytes) {
                val frame = pending.copyOf()
                pendingSize = 0
                onFrame(frame)
            }
        }
    }

    /** Emits the last complete samples exactly once, discarding an unmatched byte. */
    fun finish() {
        if (closed) return
        closed = true
        val alignedSize = pendingSize - pendingSize % 2
        pendingSize = 0
        if (alignedSize > 0) onFrame(pending.copyOf(alignedSize))
    }

    /** Drops the tail without emitting it. */
    fun cancel() {
        closed = true
        pendingSize = 0
    }
}
