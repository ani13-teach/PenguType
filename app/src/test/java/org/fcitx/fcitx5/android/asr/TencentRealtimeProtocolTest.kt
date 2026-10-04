/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.asr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class TencentRealtimeProtocolTest {
    private val voiceId = "unit-test-voice"

    private fun message(result: String? = null, final: Int = 0, voice: String = voiceId): String =
        """{"code":0,"voice_id":"$voice","final":$final${result?.let { ",\"result\":$it" }.orEmpty()}}"""

    private fun sentence(index: Int, sliceType: Int, text: String): String =
        """{"index":$index,"slice_type":$sliceType,"voice_text_str":"$text"}"""

    @Test
    fun readyRequiresSuccessfulJsonAndOccursOnce() {
        val state = TencentRealtimeProtocol(voiceId)
        assertFalse(state.isReady)
        assertEquals(listOf(TencentRealtimeProtocol.Event.Ready), state.accept(message()))
        assertTrue(state.isReady)
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message()))
    }

    @Test
    fun sliceZeroCanContainTextAndPartialsCanReviseIt() {
        val state = TencentRealtimeProtocol(voiceId)
        state.accept(message())
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.Partial(0, "开始")),
            state.accept(message(sentence(0, 0, "开始"))),
        )
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.Partial(0, "开始说话")),
            state.accept(message(sentence(0, 1, "开始说话"))),
        )
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.SentenceFinal(0, "开始说话。")),
            state.accept(message(sentence(0, 2, "开始说话。"))),
        )
    }

    @Test
    fun directStableSentenceIsValidAndPrecedesCompletion() {
        val state = TencentRealtimeProtocol(voiceId)
        assertEquals(
            listOf(
                TencentRealtimeProtocol.Event.Ready,
                TencentRealtimeProtocol.Event.SentenceFinal(5, "只有稳定句。"),
                TencentRealtimeProtocol.Event.Completed,
            ),
            state.accept(message(sentence(5, 2, "只有稳定句。"), final = 1)),
        )
        assertTrue(state.isTerminal)
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(final = 1)))
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.disconnected())
    }

    @Test
    fun stableSentenceDeduplicatesByIndexAndIgnoresLatePartials() {
        val state = TencentRealtimeProtocol(voiceId)
        state.accept(message())
        state.accept(message(sentence(2, 2, "一次。")))
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(sentence(2, 2, "一次。"))))
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(sentence(2, 2, "不同的重复结果。"))))
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(sentence(2, 1, "晚到草稿"))))
        // The same words in another sentence are legitimate, not a duplicate.
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.SentenceFinal(3, "一次。")),
            state.accept(message(sentence(3, 2, "一次。"))),
        )
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.Completed),
            state.accept(message(sentence(3, 2, "一次。"), final = 1)),
        )
    }

    @Test
    fun emptyResultFinalCompletesWithoutInventingASentence() {
        for (result in listOf(null, "null", "{}")) {
            val state = TencentRealtimeProtocol(voiceId)
            state.accept(message())
            assertEquals(
                listOf(TencentRealtimeProtocol.Event.Completed),
                state.accept(message(result, final = 1)),
            )
        }
    }

    @Test
    fun emptyPartialClearsDraftAndEmptyStableStillDeduplicates() {
        val state = TencentRealtimeProtocol(voiceId)
        state.accept(message())
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.Partial(0, "")),
            state.accept(message("""{"index":0,"slice_type":0}""")),
        )
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.SentenceFinal(0, "")),
            state.accept(message(sentence(0, 2, ""))),
        )
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(sentence(0, 2, ""))))
    }

    @Test
    fun otherVoiceCannotMakeReadyCompleteOrFailThisSession() {
        val state = TencentRealtimeProtocol(voiceId)
        assertEquals(
            emptyList<TencentRealtimeProtocol.Event>(),
            state.accept(message(sentence(0, 2, "其他会话。"), final = 1, voice = "other-voice")),
        )
        assertEquals(
            emptyList<TencentRealtimeProtocol.Event>(),
            state.accept("""{"code":4001,"voice_id":"other-voice","message":"private data"}"""),
        )
        assertFalse(state.isReady)
        assertFalse(state.isTerminal)
        assertEquals(listOf(TencentRealtimeProtocol.Event.Ready), state.accept(message()))
    }

    @Test
    fun serviceErrorIsTerminalAndDoesNotExposeServerMessage() {
        val state = TencentRealtimeProtocol(voiceId)
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.Failure("Tencent realtime ASR error (4001)")),
            state.accept("""{"code":4001,"message":"do not expose signed URL or server body"}"""),
        )
        assertFalse(state.isReady)
        assertTrue(state.isTerminal)
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(final = 1)))
        assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.disconnected())
    }

    @Test
    fun errorAfterReadyDoesNotProduceCompletion() {
        val state = TencentRealtimeProtocol(voiceId)
        state.accept(message())
        assertEquals(
            listOf(TencentRealtimeProtocol.Event.Failure("Tencent realtime ASR error (4002)")),
            state.accept("""{"code":4002,"voice_id":"$voiceId","final":1}"""),
        )
    }

    @Test
    fun malformedMessagesFailOnceWithoutMakingReady() {
        val malformed = listOf(
            "not JSON",
            "[]",
            "{}",
            """{"code":"0"}""",
            """{"code":0,"voice_id":23}""",
            """{"code":0,"final":2}""",
            """{"code":0,"final":"1"}""",
            """{"code":0,"result":[]}""",
            message("""{"index":0,"slice_type":3}"""),
            message("""{"index":-1,"slice_type":2}"""),
            message("""{"slice_type":1}"""),
            message("""{"index":0,"slice_type":1,"voice_text_str":null}"""),
        )
        for (input in malformed) {
            val state = TencentRealtimeProtocol(voiceId)
            val events = state.accept(input)
            assertEquals(input, 1, events.size)
            assertTrue(input, events.single() is TencentRealtimeProtocol.Event.Failure)
            assertFalse(input, state.isReady)
            assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(input))
        }
    }

    @Test
    fun disconnectBeforeCompletionFailsOnceEvenWithoutHandshake() {
        for (ready in listOf(false, true)) {
            val state = TencentRealtimeProtocol(voiceId)
            if (ready) state.accept(message())
            assertEquals(
                listOf(TencentRealtimeProtocol.Event.Failure("Realtime ASR disconnected before completion")),
                state.disconnected(),
            )
            assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.disconnected())
            assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(final = 1)))
        }
    }

    @Test
    fun cancelSilencesLateMessagesFailuresAndDisconnect() {
        for (ready in listOf(false, true)) {
            val state = TencentRealtimeProtocol(voiceId)
            if (ready) state.accept(message())
            state.cancel()
            assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.disconnected())
            assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.fail("Network failure"))
            assertEquals(emptyList<TencentRealtimeProtocol.Event>(), state.accept(message(sentence(0, 2, "晚到。"), final = 1)))
        }
    }
}
