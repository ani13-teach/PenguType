/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input

/** One editor's speech draft. No Android dependency; editor writes stay in the IME's cursor tracker. */
internal class SpeechDraftSession(
    val editorEpoch: Long,
    val editor: Any,
    selectionStart: Int,
    selectionEnd: Int,
) {
    data class Cursor(val start: Int, val end: Int, val composingStart: Int, val composingEnd: Int)
    enum class CursorAction { Accept, Cancel }

    fun cursorAction(cursor: Cursor, connectingSelectionMatches: Boolean): CursorAction =
        if (if (ready) consume(cursor) else connectingSelectionMatches) CursorAction.Accept
        else CursorAction.Cancel

    var ready = false
        private set
    var acceptsResults = true
        private set
    private var replacesSelection = selectionStart != selectionEnd
    private var composingUnsupported = false
    val previewOnly: Boolean
        get() = replacesSelection || composingUnsupported
    var draft = ""
        private set
    var ownsDraft = false
        private set
    private var acknowledged = Cursor(selectionStart, selectionEnd, -1, -1)
    private val predictions = ArrayDeque<Cursor>()

    fun isBound(epoch: Long, connection: Any?) =
        acceptsResults && editorEpoch == epoch && editor === connection

    /** A matching string alone is not proof: the original editor and composing span must match. */
    fun ownsSpan(epoch: Long, connection: Any?, expectedStart: Int,
                 actualStart: Int, actualEnd: Int, actualText: String): Boolean =
        ready && ownsDraft && editorEpoch == epoch && editor === connection &&
            actualStart == expectedStart && actualEnd == expectedStart + draft.length &&
            actualText == draft

    fun begin(epoch: Long, connection: Any?): Boolean {
        if (!isBound(epoch, connection)) return false
        ready = true
        return true
    }

    fun usePreviewOnly() {
        composingUnsupported = true
    }

    fun rejectPrediction() {
        if (predictions.isNotEmpty()) predictions.removeLast()
    }

    fun predict(cursor: Cursor) {
        predictions.addLast(cursor)
    }

    /** Accept batched/coalesced writes, including an older outstanding composing callback. */
    fun consume(cursor: Cursor): Boolean {
        val index = predictions.indexOf(cursor)
        if (index >= 0) {
            repeat(index + 1) { predictions.removeFirst() }
            acknowledged = cursor
            return true
        }
        return cursor == acknowledged
    }

    fun partial(text: String, write: (String) -> Boolean): Boolean {
        if (!ready || !acceptsResults) return false
        if (previewOnly || text == draft || (text.isEmpty() && !ownsDraft)) return true
        if (!write(text)) {
            // A failed editor operation must never be retried as a stable commit.
            composingUnsupported = true
            return false
        }
        draft = text
        ownsDraft = text.isNotEmpty()
        return true
    }

    fun sentence(text: String, commit: (String) -> Boolean, clear: () -> Boolean): Boolean {
        if (!ready || !acceptsResults) return false
        val success = if (text.isEmpty()) !ownsDraft || clear() else commit(text)
        if (!success) return false
        draft = ""
        ownsDraft = false
        // After a selected range has been replaced by a stable sentence, composing is safe again.
        // A genuinely unsupported editor stays in preview mode for this stream.
        if (text.isNotEmpty()) replacesSelection = false
        return true
    }

    fun stopAccepting() {
        acceptsResults = false
    }

    fun release() {
        stopAccepting()
        ready = false
        ownsDraft = false
        draft = ""
        predictions.clear()
    }
}
