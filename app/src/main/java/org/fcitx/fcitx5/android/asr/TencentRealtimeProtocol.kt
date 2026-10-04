/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.intOrNull
import okio.ByteString.Companion.toByteString
import java.net.URLEncoder
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/** Pure JVM signing and per-voice protocol state. The caller serializes access to this instance. */
class TencentRealtimeProtocol(private val voiceId: String) {
    sealed interface Event {
        data object Ready : Event
        data class Partial(val index: Int, val text: String) : Event
        data class SentenceFinal(val index: Int, val text: String) : Event
        data object Completed : Event
        data class Failure(val message: String) : Event
    }

    var isReady: Boolean = false
        private set
    var isTerminal: Boolean = false
        private set
    private val stableIndices = mutableSetOf<Int>()

    /** Never return server message text in an error: it may contain private request information. */
    fun accept(message: String): List<Event> {
        if (isTerminal) return emptyList()
        val root = runCatching { Json.parseToJsonElement(message) as? JsonObject }.getOrNull()
            ?: return fail("Invalid realtime ASR message")
        val returnedVoice = root["voice_id"]
        if (returnedVoice != null && returnedVoice != JsonNull) {
            val value = returnedVoice as? JsonPrimitive
            if (value == null || !value.isString) return fail("Invalid realtime ASR message")
            if (value.content != voiceId) return emptyList()
        }
        val code = integer(root, "code") ?: return fail("Invalid realtime ASR message")
        if (code != 0) return fail("Tencent realtime ASR error ($code)")
        val final = if (root.containsKey("final")) {
            integer(root, "final") ?: return fail("Invalid realtime ASR message")
        } else 0
        if (final !in 0..1) return fail("Invalid realtime ASR message")
        val rawResult = root["result"]
        val result = when (rawResult) {
            null, JsonNull -> null
            is JsonObject -> rawResult.takeIf { it.isNotEmpty() }
            else -> return fail("Invalid realtime ASR message")
        }
        var sentence: Event? = null
        var stableIndex: Int? = null
        if (result != null) {
            val sliceType = integer(result, "slice_type")
                ?: return fail("Invalid realtime ASR result")
            val index = integer(result, "index") ?: return fail("Invalid realtime ASR result")
            if (sliceType !in 0..2 || index < 0) return fail("Invalid realtime ASR result")
            val rawText = result["voice_text_str"]
            val text = if (rawText == null) "" else {
                val value = rawText as? JsonPrimitive
                if (value == null || !value.isString) return fail("Invalid realtime ASR result")
                value.content
            }
            // The first stable result for an index wins, including an empty sentence. Later
            // partials for that sentence cannot resurrect composing text already committed.
            if (index !in stableIndices) {
                if (sliceType == 2) {
                    sentence = Event.SentenceFinal(index, text)
                    stableIndex = index
                } else {
                    sentence = Event.Partial(index, text)
                }
            }
        }
        return buildList {
            if (!isReady) {
                isReady = true
                add(Event.Ready)
            }
            stableIndex?.let { stableIndices.add(it) }
            sentence?.let { add(it) }
            if (final == 1) {
                isTerminal = true
                add(Event.Completed)
            }
        }
    }

    fun disconnected(): List<Event> = fail("Realtime ASR disconnected before completion")

    fun fail(message: String): List<Event> {
        if (isTerminal) return emptyList()
        isTerminal = true
        return listOf(Event.Failure(message))
    }

    fun cancel() {
        isTerminal = true
    }

    private fun integer(objectValue: JsonObject, key: String): Int? =
        (objectValue[key] as? JsonPrimitive)?.takeIf { !it.isString }?.intOrNull

    companion object {
        const val engineModelType = "Hy-ASR-3.0-preview"
        const val endpoint = "wss://asr.cloud.tencent.com/asr/v2/"
        const val endMessage = "{\"type\":\"end\"}"
        const val maxDurationSeconds = 60

        /** Only the required auth/audio parameters; no assumed VAD support for the preview. */
        fun parameters(
            secretId: String,
            timestamp: Long,
            nonce: Int,
            voiceId: String,
        ): Map<String, String> = mapOf(
            "secretid" to secretId,
            "timestamp" to timestamp.toString(),
            "expired" to (timestamp + 3_600L).toString(),
            "nonce" to nonce.toString(),
            "engine_model_type" to engineModelType,
            "voice_id" to voiceId,
            "voice_format" to "1", // 16 kHz, mono PCM16. No WAV header.
        )

        /** Official signature input: host/path + '?' + ASCII-sorted, UNENCODED values. */
        fun signatureInput(appId: String, parameters: Map<String, String>): String =
            "asr.cloud.tencent.com/asr/v2/$appId?" + parameters.toSortedMap()
                .entries.joinToString("&") { (key, value) -> "$key=$value" }

        fun signature(appId: String, secretKey: String, parameters: Map<String, String>): String {
            val mac = Mac.getInstance("HmacSHA1")
            mac.init(SecretKeySpec(secretKey.toByteArray(Charsets.UTF_8), "HmacSHA1"))
            return mac.doFinal(signatureInput(appId, parameters).toByteArray(Charsets.UTF_8))
                .toByteString().base64()
        }

        /** Encode for transport only after signing; keep Base64 '+', '/', '=' in one query value. */
        fun signedUrl(appId: String, secretKey: String, parameters: Map<String, String>): String {
            val query = parameters.toSortedMap().entries.joinToString("&") { (key, value) ->
                "${urlEncode(key)}=${urlEncode(value)}"
            }
            return "$endpoint$appId?$query&signature=${urlEncode(signature(appId, secretKey, parameters))}"
        }

        private fun urlEncode(value: String): String =
            URLEncoder.encode(value, "UTF-8").replace("+", "%20")
    }
}
