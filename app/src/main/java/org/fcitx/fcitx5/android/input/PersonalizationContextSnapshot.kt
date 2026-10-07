/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input

/** An owning, bounded snapshot. Deliberately does not print editor text in toString(). */
internal class PersonalizationContextSnapshot private constructor(
    val editorEpoch: Long,
    val revision: Long,
    val leftText: String,
    val reliable: Boolean
) {
    override fun toString() = "PersonalizationContextSnapshot(epoch=$editorEpoch, revision=$revision, reliable=$reliable)"

    /** All editor positions and offsets are UTF-16; the native cursor is in codepoints. */
    class Window(
        val text: String,
        val offset: Int,
        val selectionStart: Int,
        val selectionEnd: Int,
        val composingStart: Int = -1,
        val composingEnd: Int = -1
    )

    class ReadRequest(val before: Int, val after: Int)

    companion object {
        const val MAX_CODEPOINTS = 128
        private const val MAX_UTF16 = MAX_CODEPOINTS * 2

        fun invalid(editorEpoch: Long, revision: Long) =
            PersonalizationContextSnapshot(editorEpoch, revision, "", false)

        /** Large/unknown preedits cannot justify an unbounded editor read. */
        fun request(selectionStart: Int, selectionEnd: Int,
                    composingStart: Int, composingEnd: Int): ReadRequest? {
            if (selectionStart < 0 || selectionStart != selectionEnd) return null
            if (composingStart == -1 && composingEnd == -1) return ReadRequest(MAX_UTF16, 0)
            if (composingStart < 0 || composingEnd <= composingStart ||
                composingEnd - composingStart > MAX_UTF16 ||
                selectionStart !in composingStart..composingEnd) return null
            return ReadRequest(MAX_UTF16 + selectionStart - composingStart,
                composingEnd - selectionStart)
        }

        fun capture(editorEpoch: Long, revision: Long, selectionStart: Int, selectionEnd: Int,
                    composingStart: Int = -1, composingEnd: Int = -1,
                    ownPreedit: String = "", allowed: Boolean = true,
                    read: (ReadRequest) -> Window?): PersonalizationContextSnapshot {
            val invalid = invalid(editorEpoch, revision)
            if (!allowed) return invalid
            val request = request(selectionStart, selectionEnd, composingStart, composingEnd)
                ?: return invalid
            val window = try { read(request) } catch (_: Exception) { null } ?: return invalid
            if (window.offset < 0 || window.selectionStart < 0 ||
                window.selectionStart != window.selectionEnd ||
                window.offset.toLong() + window.selectionStart != selectionStart.toLong() ||
                window.selectionStart > window.text.length ||
                window.text.length > request.before + request.after) return invalid
            val cursor = window.selectionStart
            if (!boundary(window.text, cursor)) return invalid
            val leftEnd: Int
            if (composingStart >= 0) {
                val start = composingStart - window.offset
                val end = composingEnd - window.offset
                if (start < 0 || end > window.text.length ||
                    window.composingStart != start || window.composingEnd != end ||
                    !boundary(window.text, start) || !boundary(window.text, end) ||
                    window.text.substring(start, end) != ownPreedit) return invalid
                leftEnd = start
            } else {
                // Unknown composing spans may be another IME's or the editor's unfinished text.
                if (window.composingStart != -1 || window.composingEnd != -1) return invalid
                leftEnd = cursor
            }
            var start = 0
            // A bounded UTF-16 read may start halfway through a supplementary character.
            if (leftEnd > 0 && Character.isLowSurrogate(window.text[0]) && window.offset > 0) start++
            val left = window.text.substring(start, leftEnd)
            if (!validUtf16(left)) return invalid
            val count = left.codePointCount(0, left.length)
            val bounded = if (count <= MAX_CODEPOINTS) left else
                left.substring(left.offsetByCodePoints(0, count - MAX_CODEPOINTS))
            return PersonalizationContextSnapshot(editorEpoch, revision, bounded, true)
        }

        private fun boundary(text: String, index: Int) = index in 0..text.length &&
            !(index > 0 && index < text.length && Character.isHighSurrogate(text[index - 1]) &&
                Character.isLowSurrogate(text[index]))

        private fun validUtf16(text: String): Boolean {
            var i = 0
            while (i < text.length) {
                val c = text[i++]
                if (Character.isHighSurrogate(c)) {
                    if (i == text.length || !Character.isLowSurrogate(text[i++])) return false
                } else if (Character.isLowSurrogate(c)) return false
            }
            return true
        }
    }
}
