/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input

import org.junit.Assert.*
import org.junit.Test

class PersonalizationContextSnapshotTest {
    private fun capture(text: String, cursor: Int = text.length, offset: Int = 0) =
        PersonalizationContextSnapshot.capture(7, 11, offset + cursor, offset + cursor) {
            PersonalizationContextSnapshot.Window(text, offset, cursor, cursor)
        }

    @Test fun boundsByCodepointAndPreservesSupplementaryCharacters() {
        val text = "x".repeat(130) + "\uD83D\uDE00".repeat(60)
        val snapshot = capture(text)
        assertTrue(snapshot.reliable)
        assertEquals(128, snapshot.leftText.codePointCount(0, snapshot.leftText.length))
        assertEquals("x".repeat(68) + "\uD83D\uDE00".repeat(60), snapshot.leftText)
        assertEquals(7L, snapshot.editorEpoch)
        assertEquals(11L, snapshot.revision)
    }

    @Test fun emptyEditorIsReliableButUnreadableEditorIsNot() {
        assertTrue(capture("").reliable)
        assertFalse(PersonalizationContextSnapshot.capture(7, 1, 0, 0) { null }.reliable)
        assertFalse(PersonalizationContextSnapshot.capture(7, 2, 0, 0) {
            throw IllegalStateException("unreadable")
        }.reliable)
    }

    @Test fun selectionInvalidCoordinatesAndDisallowedFieldsNeverRead() {
        var reads = 0
        fun check(start: Int, end: Int, allowed: Boolean = true) {
            val result = PersonalizationContextSnapshot.capture(1, 1, start, end, allowed = allowed) {
                reads++
                null
            }
            assertFalse(result.reliable)
            assertEquals("", result.leftText)
        }
        check(1, 2)
        check(-1, -1)
        check(0, 0, false) // password, sensitive, ASR draft, ended/unbound editor
        assertEquals(0, reads)
    }

    @Test fun excludesEntireOwnPreeditEvenWhenCursorIsInsideIt() {
        val text = "left\uD83D\uDE00nihao"
        val result = PersonalizationContextSnapshot.capture(1, 2, 8, 8,
            6, 11, "nihao") {
            assertEquals(258, it.before)
            assertEquals(3, it.after)
            PersonalizationContextSnapshot.Window(text, 0, 8, 8, 6, 11)
        }
        assertTrue(result.reliable)
        assertEquals("left\uD83D\uDE00", result.leftText)
    }

    @Test fun preeditOwnershipRequiresBothSpanAndExactText() {
        fun check(spanStart: Int, spanEnd: Int, actual: String) =
            PersonalizationContextSnapshot.capture(1, 1, 7, 7, 4, 7, "abc") {
                PersonalizationContextSnapshot.Window(actual, 0, 7, 7, spanStart, spanEnd)
            }
        assertFalse(check(-1, -1, "leftabc").reliable)
        assertFalse(check(4, 7, "leftxyz").reliable)
        assertFalse(check(3, 7, "leftabc").reliable)
    }

    @Test fun unknownComposingTextIsNeverContext() {
        val result = PersonalizationContextSnapshot.capture(1, 1, 7, 7) {
            PersonalizationContextSnapshot.Window("leftabc", 0, 7, 7, 4, 7)
        }
        assertFalse(result.reliable)
    }

    @Test fun staleOrUnknownAbsoluteCoordinatesFailClosed() {
        val text = "hello"
        assertTrue(capture(text, offset = 100).reliable)
        fun check(offset: Int, start: Int, end: Int = start) =
            PersonalizationContextSnapshot.capture(1, 1, 105, 105) {
                PersonalizationContextSnapshot.Window(text, offset, start, end)
            }
        assertFalse(check(-1, 5).reliable)
        assertFalse(check(99, 5).reliable)
        assertFalse(check(100, 4).reliable)
        assertFalse(check(100, 5, 4).reliable)
        assertFalse(check(Int.MAX_VALUE, 5).reliable)
    }

    @Test fun boundedReadMayDropOnlyItsLeadingPartialSurrogate() {
        val truncated = "\uDE00left"
        assertEquals("left", capture(truncated, offset = 9).leftText)
        assertFalse(capture(truncated).reliable)
        assertFalse(capture("a\uDE00b").reliable)
        assertFalse(capture("a\uD83D").reliable)
        assertFalse(capture("a\uD83D\uDE00b", cursor = 2).reliable)
    }

    @Test fun splitPreeditBoundaryAndOversizedReadsFailClosed() {
        val split = PersonalizationContextSnapshot.capture(1, 1, 4, 4, 2, 4, "\uDE00b") {
            PersonalizationContextSnapshot.Window("a\uD83D\uDE00b", 0, 4, 4, 2, 4)
        }
        assertFalse(split.reliable)
        assertFalse(capture("x".repeat(257)).reliable)
        assertNull(PersonalizationContextSnapshot.request(400, 400, 0, 400))
        assertNull(PersonalizationContextSnapshot.request(4, 4, -1, 4))
        assertNull(PersonalizationContextSnapshot.request(9, 9, 4, 7))
    }

    @Test fun metadataNeverFormatsEditorText() {
        val snapshot = capture("private editor content")
        assertFalse(snapshot.toString().contains("private editor content"))
        val invalid = PersonalizationContextSnapshot.invalid(9, 17)
        assertFalse(invalid.reliable)
        assertEquals("", invalid.leftText)
    }
}
