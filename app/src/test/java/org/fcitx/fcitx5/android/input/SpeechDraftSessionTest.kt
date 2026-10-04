/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.input

import org.junit.Assert.*
import org.junit.Test

class SpeechDraftSessionTest {
    private class Editor(initial: String, var start: Int = initial.length, var end: Int = start) {
        var text = initial
        var composingStart = -1
        var composingEnd = -1
        var supportsComposing = true
        var acceptsCommit = true
        var writes = 0
        var commits = 0

        fun partial(value: String): Boolean {
            writes++
            if (!supportsComposing) return false
            replace(value)
            composingStart = if (value.isEmpty()) -1 else start - value.length
            composingEnd = if (value.isEmpty()) -1 else start
            return true
        }

        fun commit(value: String): Boolean {
            if (!acceptsCommit) return false
            replace(value)
            composingStart = -1
            composingEnd = -1
            commits++
            return true
        }

        private fun replace(value: String) {
            val from = if (composingStart >= 0) composingStart else start
            val to = if (composingStart >= 0) composingEnd else end
            text = text.replaceRange(from, to, value)
            start = from + value.length
            end = start
        }

        fun clear(session: SpeechDraftSession, epoch: Long = 7): Boolean {
            if (!session.ownsDraft) return true
            val actual = if (composingStart >= 0) text.substring(composingStart, composingEnd) else ""
            if (!session.ownsSpan(epoch, this, start - session.draft.length,
                    composingStart, composingEnd, actual)) return false
            return partial("")
        }

        fun session(): SpeechDraftSession = SpeechDraftSession(7, this, start, end).also {
            assertTrue(it.begin(7, this))
        }
    }

    @Test
    fun predictedCursorIsAcceptedAndUserMovementCancelsTheStream() {
        val editor = Editor("prefix")
        val session = editor.session()
        val firstPartial = SpeechDraftSession.Cursor(11, 11, 6, 11)
        session.predict(firstPartial)
        assertEquals(SpeechDraftSession.CursorAction.Accept,
            session.cursorAction(firstPartial, connectingSelectionMatches = false))
        assertEquals(SpeechDraftSession.CursorAction.Cancel,
            session.cursorAction(SpeechDraftSession.Cursor(2, 2, 6, 11), connectingSelectionMatches = false))
    }

    @Test
    fun connectingCursorIsAcceptedOnlyWhenTheOriginalSelectionMatches() {
        val editor = Editor("prefix")
        val session = SpeechDraftSession(7, editor, 6, 6)
        assertEquals(SpeechDraftSession.CursorAction.Accept,
            session.cursorAction(SpeechDraftSession.Cursor(6, 6, -1, -1), true))
        assertEquals(SpeechDraftSession.CursorAction.Cancel,
            session.cursorAction(SpeechDraftSession.Cursor(2, 2, -1, -1), false))
    }

    @Test
    fun correctionsReplaceDraftAndStableSentenceCommitsOnce() {
        val editor = Editor("prefix:")
        val session = editor.session()
        assertTrue(session.partial("hello", editor::partial))
        assertTrue(session.partial("hello world", editor::partial))
        assertTrue(session.partial("hello word", editor::partial))
        assertEquals("prefix:hello word", editor.text)
        assertEquals(0, editor.commits)
        assertTrue(session.sentence("hello world.", editor::commit) { editor.clear(session) })
        assertEquals("prefix:hello world.", editor.text)
        assertEquals(1, editor.commits)
        assertFalse(session.ownsDraft)
        assertTrue(session.partial("next", editor::partial))
        session.stopAccepting()
        assertTrue(editor.clear(session))
        session.release()
        assertEquals("prefix:hello world.", editor.text)
    }

    @Test
    fun selectedOriginalIsUntouchedByPartialsAndCancel() {
        val editor = Editor("keep ORIGINAL tail", 5, 13)
        val session = editor.session()
        assertTrue(session.partial("temporary", editor::partial))
        assertEquals("keep ORIGINAL tail", editor.text)
        assertEquals(0, editor.writes)
        assertTrue(editor.clear(session))
        session.release()
        assertEquals("keep ORIGINAL tail", editor.text)
        assertEquals(5, editor.start)
        assertEquals(13, editor.end)
    }

    @Test
    fun stableSentenceReplacesSelectionAndNextSentenceCanCompose() {
        val editor = Editor("keep ORIGINAL tail", 5, 13)
        val session = editor.session()
        session.partial("draft", editor::partial)
        assertTrue(session.sentence("final", editor::commit) { editor.clear(session) })
        assertEquals("keep final tail", editor.text)
        assertFalse(session.previewOnly)
        session.partial(" next", editor::partial)
        assertEquals("keep final next tail", editor.text)
        assertTrue(editor.clear(session))
        assertEquals("keep final tail", editor.text)
    }

    @Test
    fun unsupportedComposingUsesPreviewAndOnlyStableSentencesWrite() {
        val editor = Editor("original").apply { supportsComposing = false }
        val session = editor.session()
        assertFalse(session.partial("partial", editor::partial))
        assertTrue(session.previewOnly)
        assertFalse(session.ownsDraft)
        session.partial("corrected", editor::partial)
        assertEquals(1, editor.writes)
        assertEquals("original", editor.text)
        assertTrue(session.sentence("final", editor::commit) { editor.clear(session) })
        assertTrue(session.previewOnly)
        session.partial("next", editor::partial)
        assertEquals(1, editor.writes)
        assertEquals("originalfinal", editor.text)
    }

    @Test
    fun editorWithoutStyledReadsCanUsePreviewBeforeFirstWrite() {
        val editor = Editor("original")
        val session = editor.session()
        session.usePreviewOnly()
        session.partial("draft", editor::partial)
        assertEquals(0, editor.writes)
        assertTrue(session.sentence("stable", editor::commit) { editor.clear(session) })
        assertTrue(session.previewOnly)
        assertEquals("originalstable", editor.text)
    }

    @Test
    fun emptyStableSentenceRemovesDraftWithoutCommittingAndEmptyPartialNeverDeletesSelection() {
        val editor = Editor("before")
        val session = editor.session()
        session.partial("unfinished", editor::partial)
        assertTrue(session.sentence("", editor::commit) { editor.clear(session) })
        assertEquals("before", editor.text)
        assertEquals(0, editor.commits)
        assertFalse(session.ownsDraft)
        session.partial("", editor::partial)
        assertEquals("before", editor.text)
    }

    @Test
    fun emptySentenceDoesNotConsumeProtectedSelection() {
        val editor = Editor("original", 0, 8)
        val session = editor.session()
        assertTrue(session.sentence("", editor::commit) { editor.clear(session) })
        assertTrue(session.previewOnly)
        session.partial("late draft", editor::partial)
        assertEquals("original", editor.text)
        assertEquals(0, editor.writes)
        assertEquals(0, editor.commits)
    }

    @Test
    fun directStableSentenceWorksWithoutAnyPartial() {
        val editor = Editor("prefix")
        val session = editor.session()
        assertTrue(session.sentence("first", editor::commit) { editor.clear(session) })
        assertTrue(session.sentence("second", editor::commit) { editor.clear(session) })
        assertEquals("prefixfirstsecond", editor.text)
        assertEquals(2, editor.commits)
    }

    @Test
    fun lateCallbacksCannotReviveCancelledDraft() {
        val editor = Editor("original")
        val session = editor.session()
        session.partial("draft", editor::partial)
        session.stopAccepting()
        assertTrue(editor.clear(session))
        session.release()
        assertFalse(session.partial("late", editor::partial))
        assertFalse(session.sentence("late final", editor::commit) { editor.clear(session) })
        assertFalse(session.begin(7, editor))
        assertEquals("original", editor.text)
        assertEquals(0, editor.commits)
    }

    @Test
    fun sameConnectionInNewEditorEpochCannotOwnOrStartDraft() {
        val editor = Editor("original")
        val session = editor.session()
        session.partial("draft", editor::partial)
        assertFalse(session.isBound(8, editor))
        assertFalse(session.begin(8, editor))
        assertFalse(editor.clear(session, 8))
        assertFalse(session.isBound(7, Editor("other")))
        assertEquals("originaldraft", editor.text)
    }

    @Test
    fun droppedOrChangedSpanCannotBeDeletedEvenWhenTextLooksLikeDraft() {
        val editor = Editor("original")
        val session = editor.session()
        session.partial("draft", editor::partial)
        editor.composingStart = -1
        editor.composingEnd = -1
        assertFalse(editor.clear(session))
        assertEquals("originaldraft", editor.text)
        assertEquals(0, editor.commits)
        assertFalse(session.ownsSpan(7, editor, 8, 7, 12, "draft"))
        assertFalse(session.ownsSpan(7, editor, 8, 8, 13, "other"))
    }

    @Test
    fun batchedAndDelayedProgramCursorCallbacksAreAcceptedButUserMoveOrSpanLossIsRejected() {
        val editor = Editor("prefix")
        val session = editor.session()
        val first = SpeechDraftSession.Cursor(9, 9, 6, 9)
        val second = SpeechDraftSession.Cursor(12, 12, 6, 12)
        val final = SpeechDraftSession.Cursor(12, 12, -1, -1)
        session.predict(first)
        session.predict(second)
        session.predict(final)
        assertTrue(session.consume(first))
        assertTrue(session.consume(second))
        assertFalse(session.consume(SpeechDraftSession.Cursor(12, 12, -1, 12)))
        assertTrue(session.consume(final))
        assertFalse(session.consume(first))
        assertFalse(session.consume(SpeechDraftSession.Cursor(4, 4, -1, -1)))
        session.predict(first)
        session.predict(second)
        assertTrue(session.consume(second))
        assertFalse(session.consume(first))
        assertFalse(session.consume(SpeechDraftSession.Cursor(12, 12, -1, -1)))
    }

    @Test
    fun failedEditorWriteDoesNotBecomeAnAcknowledgedPrediction() {
        val editor = Editor("")
        val session = editor.session()
        val attempted = SpeechDraftSession.Cursor(5, 5, 0, 5)
        session.predict(attempted)
        session.rejectPrediction()
        assertFalse(session.consume(attempted))
        assertTrue(session.consume(SpeechDraftSession.Cursor(0, 0, -1, -1)))
    }

    @Test
    fun failedCommitLeavesDraftOwnedForSafeCancellation() {
        val editor = Editor("original")
        val session = editor.session()
        session.partial("draft", editor::partial)
        editor.acceptsCommit = false
        assertFalse(session.sentence("final", editor::commit) { editor.clear(session) })
        assertTrue(session.ownsDraft)
        assertTrue(editor.clear(session))
        assertEquals("original", editor.text)
        assertEquals(0, editor.commits)
    }

    @Test
    fun connectingSessionNeverWritesAndFailedStartPreservesOriginalSelection() {
        val editor = Editor("selected", 0, 8)
        val session = SpeechDraftSession(7, editor, 0, 8)
        assertFalse(session.partial("early", editor::partial))
        assertFalse(session.sentence("early", editor::commit) { editor.clear(session) })
        session.release()
        assertEquals("selected", editor.text)
        assertEquals(0, editor.writes)
        assertEquals(0, editor.commits)
    }
}
