/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.put
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody

/** Called once on the IO dispatcher; the immutable request body is replayable without re-encoding. */
internal object AsrHttpProtocol {
    fun request(provider: AsrSettings.Provider, apiKey: String, encodedAudio: String, format: AsrAudioFormat): Request {
        val body = when (provider) {
            AsrSettings.Provider.MiMo -> buildJsonObject {
                put("model", provider.model)
                put("messages", buildJsonArray {
                    add(buildJsonObject {
                        put("role", "user")
                        put("content", buildJsonArray {
                            add(buildJsonObject {
                                put("type", "input_audio")
                                put("input_audio", buildJsonObject {
                                    put("data", "data:${format.mimeType};base64,$encodedAudio")
                                })
                            })
                        })
                    })
                })
                put("asr_options", buildJsonObject { put("language", "auto") })
            }
            AsrSettings.Provider.Hunyuan -> buildJsonObject {
                put("model", provider.model)
                put("data", encodedAudio)
                put("voice_encode_format", format.wireName)
            }
            AsrSettings.Provider.TencentRealtime ->
                throw AsrException("Tencent realtime ASR requires a streaming session")
        }.toString().toRequestBody("application/json; charset=utf-8".toMediaType())
        return Request.Builder()
            .url(provider.endpoint)
            .header("Accept", "application/json")
            .apply {
                if (provider == AsrSettings.Provider.MiMo) header("api-key", apiKey)
                else header("Authorization", "Bearer $apiKey")
            }
            .post(body)
            .build()
    }

    fun text(provider: AsrSettings.Provider, response: String): String {
        try {
            val root = Json.parseToJsonElement(response).jsonObject
            val result = when (provider) {
                AsrSettings.Provider.MiMo -> root["choices"]?.jsonArray?.firstOrNull()?.jsonObject
                    ?.get("message")?.jsonObject?.get("content")?.jsonPrimitive?.contentOrNull
                AsrSettings.Provider.Hunyuan -> root["output"]?.jsonObject
                    ?.get("text")?.jsonPrimitive?.contentOrNull
                AsrSettings.Provider.TencentRealtime -> null
            }
            return result?.trim().orEmpty().ifEmpty { throw AsrException("${provider.model} did not return recognition text") }
        } catch (error: AsrException) {
            throw error
        } catch (_: Exception) {
            throw AsrException("${provider.model} returned invalid JSON")
        }
    }
}
