/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import org.junit.Assert.*
import org.junit.Test

class RealtimeTranscriptTest {
    @Test fun onlySubmittedStableSentencesEnterHistory() {
        val transcript = RealtimeTranscript()
        assertTrue(transcript.deliver("first") { true })
        assertFalse(transcript.deliver("rejected") { false })
        assertTrue(transcript.deliver("second") { true })
        var history = ""
        transcript.finish { history = it }
        assertEquals("firstsecond", history)
    }

    @Test fun successfulCommitWithReentrantCancelIsIncludedExactlyOnce() {
        val transcript = RealtimeTranscript()
        var history: String? = null
        var calls = 0
        transcript.deliver("confirmed") {
            transcript.finish { history = it; calls++ }
            assertNull(history)
            true
        }
        assertEquals("confirmed", history)
        assertEquals(1, calls)
        transcript.finish { calls++ }
        assertEquals(1, calls)
    }

    @Test fun rejectedCommitWithReentrantCancelIsNotIncluded() {
        val transcript = RealtimeTranscript()
        var history: String? = null
        transcript.deliver("previous") { true }
        transcript.deliver("not submitted") {
            transcript.finish { history = it }
            false
        }
        assertEquals("previous", history)
    }

    @Test fun throwingEditorStillSettlesPreviouslyConfirmedText() {
        val transcript = RealtimeTranscript()
        var history: String? = null
        transcript.deliver("previous") { true }
        try {
            transcript.deliver("failed") {
                transcript.finish { history = it }
                throw IllegalStateException("editor failed")
            }
            fail("Expected editor exception")
        } catch (_: IllegalStateException) {
            assertEquals("previous", history)
        }
    }

    @Test fun lateStableCallbackCannotWriteAfterFinish() {
        val transcript = RealtimeTranscript()
        transcript.finish { assertEquals("", it) }
        var committed = false
        assertFalse(transcript.deliver("late") { committed = true; true })
        assertFalse(committed)
    }
}
