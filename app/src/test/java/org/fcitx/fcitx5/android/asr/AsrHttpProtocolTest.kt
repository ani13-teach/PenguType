/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import okhttp3.Request
import okio.Buffer
import org.junit.Assert.*
import org.junit.Test
import java.util.Base64

class AsrHttpProtocolTest {
    @Test fun mimoUsesCorrectMimeTypeForBothFormats() {
        for (format in AsrAudioFormat.entries) {
            val request = AsrHttpProtocol.request(AsrSettings.Provider.MiMo, "test-key", "AQID", format)
            val root = Json.parseToJsonElement(body(request)).jsonObject
            val content = root["messages"]!!.jsonArray[0].jsonObject["content"]!!.jsonArray[0].jsonObject
            val input = content["input_audio"]!!.jsonObject["data"]!!.jsonPrimitive.content
            assertEquals("data:${format.mimeType};base64,AQID", input)
            assertEquals("mimo-v2.5-asr", root["model"]!!.jsonPrimitive.content)
            assertEquals("test-key", request.header("api-key"))
            assertNull(request.header("Authorization"))
        }
    }

    @Test fun hunyuanUsesActualEncodingWithoutDataUri() {
        for (format in AsrAudioFormat.entries) {
            val request = AsrHttpProtocol.request(AsrSettings.Provider.Hunyuan, "test-key", "AQID", format)
            val root = Json.parseToJsonElement(body(request)).jsonObject
            assertEquals(format.wireName, root["voice_encode_format"]!!.jsonPrimitive.content)
            assertEquals("AQID", root["data"]!!.jsonPrimitive.content)
            assertEquals("hy-asr-3.0-preview", root["model"]!!.jsonPrimitive.content)
            assertEquals("Bearer test-key", request.header("Authorization"))
            assertNull(request.header("api-key"))
        }
    }

    @Test fun requestCanBeReplayedWithoutRebuildingOrMutatingAudio() {
        val bytes = Mp3AudioEncoder.encode(sinePcm(250))
        val base64 = Base64.getEncoder().encodeToString(bytes)
        for (provider in listOf(AsrSettings.Provider.MiMo, AsrSettings.Provider.Hunyuan)) {
            val request = AsrHttpProtocol.request(provider, "test-key", base64, AsrAudioFormat.Mp3)
            val first = body(request)
            assertEquals(first, body(request))
            assertEquals(first.toByteArray().size.toLong(), request.body!!.contentLength())
            assertTrue(first.contains(base64))
            assertEquals("application/json; charset=utf-8", request.body!!.contentType().toString())
        }
    }

    @Test fun bothProvidersParseAndTrimRecognitionText() {
        assertEquals("你好", AsrHttpProtocol.text(AsrSettings.Provider.MiMo,
            """{"choices":[{"message":{"content":" 你好 "}}]}"""))
        assertEquals("hello", AsrHttpProtocol.text(AsrSettings.Provider.Hunyuan,
            """{"output":{"text":" hello "}}"""))
    }

    @Test fun invalidAndMissingResponsesAreRecognitionErrors() {
        for (provider in listOf(AsrSettings.Provider.MiMo, AsrSettings.Provider.Hunyuan)) {
            for (response in listOf("not-json", "{}", """{"choices":3}""", """{"output":[]}""")) {
                try {
                    AsrHttpProtocol.text(provider, response)
                    fail("Expected recognition error")
                } catch (error: AsrException) {
                    assertFalse(error.message.orEmpty().contains(response))
                }
            }
        }
    }

    @Test(expected = AsrException::class)
    fun realtimeCannotEnterTheHttpUploadPath() {
        AsrHttpProtocol.request(AsrSettings.Provider.TencentRealtime, "test-key", "AQID", AsrAudioFormat.Mp3)
    }

    private fun body(request: Request): String = Buffer().also { request.body!!.writeTo(it) }.readUtf8()
}
