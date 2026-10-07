/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input

import android.os.Build
import android.text.InputType
import android.text.Spanned
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.widget.EditText
import androidx.test.platform.app.InstrumentationRegistry
import org.fcitx.fcitx5.android.core.CapabilityFlag
import org.fcitx.fcitx5.android.core.CapabilityFlags
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test

/** Dedicated in-memory real Android editors; never starts an engine or changes user dictionaries. */
class PersonalizationEditorInstrumentationTest {
    private fun withEditor(block: (EditText, InputConnection) -> Unit) {
        assumeTrue(Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        check(instrumentation.targetContext.packageName.endsWith(".debug"))
        instrumentation.runOnMainSync {
            val editor = EditText(instrumentation.targetContext)
            editor.inputType = InputType.TYPE_CLASS_TEXT
            editor.setText("prefix\uD83D\uDE00")
            editor.setSelection(editor.text.length)
            val connection = requireNotNull(editor.onCreateInputConnection(EditorInfo()))
            block(editor, connection)
            connection.closeConnection()
        }
    }

    private fun snapshot(editor: EditText, ic: InputConnection, epoch: Long,
                         composingStart: Int = -1, composingEnd: Int = -1,
                         preedit: String = "", allowed: Boolean = true): PersonalizationContextSnapshot =
        PersonalizationContextSnapshot.capture(epoch, 1, editor.selectionStart, editor.selectionEnd,
            composingStart, composingEnd, preedit, allowed) { request ->
            check(Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            val surrounding = ic.getSurroundingText(request.before, request.after,
                InputConnection.GET_TEXT_WITH_STYLES) ?: return@capture null
            val styled = surrounding.text as? Spanned
            val spans = styled?.getSpans(0, styled.length, Any::class.java)?.filter {
                styled.getSpanFlags(it) and Spanned.SPAN_COMPOSING != 0
            }.orEmpty()
            PersonalizationContextSnapshot.Window(surrounding.text.toString(), surrounding.offset,
                surrounding.selectionStart, surrounding.selectionEnd,
                if (spans.isEmpty()) -1 else spans.minOf { styled!!.getSpanStart(it) },
                if (spans.isEmpty()) -1 else spans.maxOf { styled!!.getSpanEnd(it) })
        }

    @Test fun realEditorExcludesPreeditAndKeepsCommitTransaction() = withEditor { editor, ic ->
        assertEquals("prefix\uD83D\uDE00", snapshot(editor, ic, 1).leftText)
        val start = editor.selectionStart
        assertTrue(ic.setComposingText("nihao", 1))
        val composing = snapshot(editor, ic, 1, start, start + 5, "nihao")
        assertTrue(composing.reliable)
        assertEquals("prefix\uD83D\uDE00", composing.leftText)
        assertTrue(ic.commitText("你好", 1))
        assertEquals("prefix\uD83D\uDE00你好", editor.text.toString())
        assertEquals("prefix\uD83D\uDE00你好", snapshot(editor, ic, 1).leftText)
    }

    @Test fun selectionAndSensitiveFieldProduceInvalidSnapshots() = withEditor { editor, ic ->
        editor.setSelection(0, 2)
        assertFalse(snapshot(editor, ic, 2).reliable)
        editor.setSelection(editor.text.length)
        editor.inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_VARIATION_PASSWORD
        val flags = CapabilityFlags.fromEditorInfo(EditorInfo().apply { inputType = editor.inputType })
        assertTrue(flags.has(CapabilityFlag.Password))
        val privateContext = snapshot(editor, ic, 3, allowed = !flags.has(CapabilityFlag.Password))
        assertFalse(privateContext.reliable)
        assertEquals("", privateContext.leftText)
    }

    @Test fun newFieldAndAsrIsolationCannotReusePreviousSnapshot() = withEditor { editor, ic ->
        val previous = snapshot(editor, ic, 4)
        editor.setText("different field")
        editor.setSelection(editor.text.length)
        val next = snapshot(editor, ic, 5)
        assertTrue(next.reliable)
        assertEquals(5L, next.editorEpoch)
        assertEquals("different field", next.leftText)
        assertEquals("prefix\uD83D\uDE00", previous.leftText)
        assertFalse(snapshot(editor, ic, 5, allowed = false).reliable)
    }
}
