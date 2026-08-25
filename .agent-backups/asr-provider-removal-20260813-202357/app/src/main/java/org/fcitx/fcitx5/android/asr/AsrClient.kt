/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.content.Context
import android.util.Base64
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.put
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString.Companion.toByteString
import java.net.HttpURLConnection
import java.net.URL
import java.util.UUID
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

class AsrException(message: String, cause: Throwable? = null) : Exception(message, cause)

/** Dispatches recorded audio to the selected provider's pay-as-you-go API. */
class AsrClient(private val context: Context) {
    suspend fun recognize(audio: RecordedAudio): String {
        val provider = AsrSettings.provider(context)
        val apiKey = AsrSettings.apiKey(context, provider)
            ?: throw AsrException("${provider.model} API Key is not configured")
        return when (provider) {
            AsrSettings.Provider.MiMo -> recognizeMiMo(audio, apiKey)
            AsrSettings.Provider.QwenFlash -> recognizeQwenFlash(audio, apiKey)
            AsrSettings.Provider.QwenStreaming -> recognizeQwenStreaming(audio, apiKey)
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

    private suspend fun recognizeQwenFlash(audio: RecordedAudio, apiKey: String): String {
        val provider = AsrSettings.Provider.QwenFlash
        val body = buildJsonObject {
            put("model", provider.model)
            put("input", buildJsonObject {
                put("messages", buildJsonArray {
                    add(buildJsonObject {
                        put("role", "user")
                        put("content", buildJsonArray { add(inputAudio(audio, includeDataUri = true)) })
                    })
                })
            })
            put("parameters", buildJsonObject {
                put("format", "wav")
                put("sample_rate", 16_000)
            })
        }.toString()
        val response = post(provider, apiKey, body, "Authorization", "Bearer ")
        val root = parseJson(response, provider.model)
        val content = root["output"]?.jsonObject?.get("choices")?.jsonArray?.firstOrNull()
            ?.jsonObject?.get("message")?.jsonObject?.get("content")
        return extractText(content).ifEmpty {
            throw AsrException("Qwen Audio did not return recognition text")
        }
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

    private suspend fun recognizeQwenStreaming(audio: RecordedAudio, apiKey: String): String =
        suspendCancellableCoroutine { continuation ->
            val provider = AsrSettings.Provider.QwenStreaming
            val taskId = UUID.randomUUID().toString()
            val results = sortedMapOf<Int, String>()
            val request = Request.Builder()
                .url(provider.endpoint)
                .header("Authorization", "Bearer $apiKey")
                .build()
            var socket: WebSocket? = null
            val listener = object : WebSocketListener() {
                override fun onOpen(webSocket: WebSocket, response: Response) {
                    webSocket.send(buildJsonObject {
                        put("header", buildJsonObject {
                            put("action", "run-task")
                            put("task_id", taskId)
                            put("streaming", "duplex")
                        })
                        put("payload", buildJsonObject {
                            put("task_group", "audio")
                            put("task", "asr")
                            put("function", "recognition")
                            put("model", provider.model)
                            put("parameters", buildJsonObject {
                                put("format", "wav")
                                put("sample_rate", 16_000)
                            })
                            put("input", buildJsonObject {})
                        })
                    }.toString())
                }

                override fun onMessage(webSocket: WebSocket, text: String) {
                    try {
                        val root = Json.parseToJsonElement(text).jsonObject
                        val header = root["header"]?.jsonObject ?: return
                        when (header["event"]?.jsonPrimitive?.contentOrNull) {
                            "task-started" -> {
                                audio.wav.asSequence().chunked(3_200).forEach { chunk ->
                                    if (!webSocket.send(chunk.toByteArray().toByteString())) {
                                        throw AsrException("Unable to send audio to Qwen Streaming")
                                    }
                                }
                                webSocket.send(finishTask(taskId))
                            }
                            "result-generated" -> {
                                val sentence = root["payload"]?.jsonObject?.get("output")?.jsonObject
                                    ?.get("sentence")?.jsonObject ?: return
                                if (sentence["sentence_end"]?.jsonPrimitive?.booleanOrNull == true) {
                                    val id = sentence["sentence_id"]?.jsonPrimitive?.contentOrNull?.toIntOrNull()
                                        ?: results.size
                                    val value = sentence["text"]?.jsonPrimitive?.contentOrNull?.trim().orEmpty()
                                    if (value.isNotEmpty()) results[id] = value
                                }
                            }
                            "task-finished" -> {
                                val value = results.values.joinToString("").trim()
                                if (continuation.isActive) {
                                    if (value.isEmpty()) continuation.resumeWithException(
                                        AsrException("Qwen Streaming did not return recognition text")
                                    ) else continuation.resume(value)
                                }
                                webSocket.close(1000, "done")
                            }
                            "task-failed" -> throw AsrException(
                                header["error_message"]?.jsonPrimitive?.contentOrNull
                                    ?: "Qwen Streaming task failed"
                            )
                        }
                    } catch (error: Exception) {
                        if (continuation.isActive) continuation.resumeWithException(
                            if (error is AsrException) error else AsrException("Invalid Qwen Streaming response", error)
                        )
                        webSocket.cancel()
                    }
                }

                override fun onFailure(webSocket: WebSocket, error: Throwable, response: Response?) {
                    if (continuation.isActive) continuation.resumeWithException(
                        AsrException("Unable to contact Qwen Streaming ASR", error)
                    )
                }
            }
            socket = webSocketClient.newWebSocket(request, listener)
            continuation.invokeOnCancellation { socket?.cancel() }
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

    private fun extractText(content: JsonElement?): String = when (content) {
        null -> ""
        is kotlinx.serialization.json.JsonPrimitive -> content.contentOrNull.orEmpty().trim()
        is kotlinx.serialization.json.JsonArray -> content.mapNotNull { item ->
            runCatching {
                val obj = item.jsonObject
                obj["text"]?.jsonPrimitive?.contentOrNull
                    ?: obj["transcript"]?.jsonPrimitive?.contentOrNull
            }.getOrNull()
        }.joinToString("").trim()
        else -> ""
    }

    private fun finishTask(taskId: String) = buildJsonObject {
        put("header", buildJsonObject {
            put("action", "finish-task")
            put("task_id", taskId)
            put("streaming", "duplex")
        })
        put("payload", buildJsonObject { put("input", buildJsonObject {}) })
    }.toString()

    companion object {
        private val webSocketClient = OkHttpClient.Builder()
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(90, TimeUnit.SECONDS)
            .build()
    }
}
