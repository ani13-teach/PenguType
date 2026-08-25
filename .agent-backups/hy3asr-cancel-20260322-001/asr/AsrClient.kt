/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.content.Context
import android.util.Base64
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.put
import java.net.HttpURLConnection
import java.net.URL

class AsrException(message: String, cause: Throwable? = null) : Exception(message, cause)

/** Dispatches recorded audio to the selected provider's pay-as-you-go API. */
class AsrClient(private val context: Context) {
    suspend fun recognize(audio: RecordedAudio): String {
        val provider = AsrSettings.provider(context)
        val apiKey = AsrSettings.apiKey(context, provider)
            ?: throw AsrException("${provider.model} API Key is not configured")
        return when (provider) {
            AsrSettings.Provider.MiMo -> recognizeMiMo(audio, apiKey)
            AsrSettings.Provider.Hunyuan -> recognizeHunyuan(audio, apiKey)
        }
    }

    private suspend fun recognizeMiMo(audio: RecordedAudio, apiKey: String): String {
        val provider = AsrSettings.Provider.MiMo
        val body = buildJsonObject {
            put("model", provider.model)
            put("messages", buildJsonArray {
                add(buildJsonObject {
                    put("role", "user")
                    put("content", buildJsonArray {
                        add(inputAudio(audio, includeDataUri = true))
                    })
                })
            })
            put("asr_options", buildJsonObject { put("language", "auto") })
        }.toString()
        val response = post(provider, apiKey, body, "api-key")
        val root = parseJson(response, provider.model)
        return root["choices"]?.jsonArray?.firstOrNull()?.jsonObject
            ?.get("message")?.jsonObject?.get("content")?.jsonPrimitive?.contentOrNull
            ?.trim().orEmpty().ifEmpty { throw AsrException("MiMo did not return recognition text") }
    }

    private suspend fun recognizeHunyuan(audio: RecordedAudio, apiKey: String): String {
        val provider = AsrSettings.Provider.Hunyuan
        val body = buildJsonObject {
            put("model", provider.model)
            put("data", Base64.encodeToString(audio.wav, Base64.NO_WRAP))
            put("voice_encode_format", "wav")
        }.toString()
        val response = post(provider, apiKey, body, "Authorization", "Bearer ")
        val root = parseJson(response, provider.model)
        return root["output"]?.jsonObject?.get("text")?.jsonPrimitive?.contentOrNull
            ?.trim().orEmpty().ifEmpty { throw AsrException("Hy ASR did not return recognition text") }
    }

    private suspend fun post(
        provider: AsrSettings.Provider,
        apiKey: String,
        requestBody: String,
        authHeader: String,
        authPrefix: String = ""
    ): String = withContext(Dispatchers.IO) {
        val connection = URL(provider.endpoint).openConnection() as HttpURLConnection
        try {
            connection.requestMethod = "POST"
            connection.connectTimeout = 15_000
            connection.readTimeout = 90_000
            connection.doOutput = true
            connection.setRequestProperty("Content-Type", "application/json; charset=utf-8")
            connection.setRequestProperty("Accept", "application/json")
            connection.setRequestProperty(authHeader, authPrefix + apiKey)
            connection.outputStream.bufferedWriter(Charsets.UTF_8).use { it.write(requestBody) }
            val code = connection.responseCode
            val response = (if (code in 200..299) connection.inputStream else connection.errorStream)
                ?.bufferedReader(Charsets.UTF_8)?.use { it.readText() }.orEmpty()
            if (code !in 200..299) {
                throw AsrException("${provider.model} request failed ($code): ${response.take(300)}")
            }
            response
        } catch (error: AsrException) {
            throw error
        } catch (error: Exception) {
            throw AsrException("Unable to contact ${provider.model}", error)
        } finally {
            connection.disconnect()
        }
    }

    private fun inputAudio(audio: RecordedAudio, includeDataUri: Boolean) = buildJsonObject {
        put("type", "input_audio")
        put("input_audio", buildJsonObject {
            val encoded = Base64.encodeToString(audio.wav, Base64.NO_WRAP)
            put("data", if (includeDataUri) "data:audio/wav;base64,$encoded" else encoded)
        })
    }

    private fun parseJson(response: String, model: String) = runCatching {
        Json.parseToJsonElement(response).jsonObject
    }.getOrElse { throw AsrException("$model returned invalid JSON") }

}
