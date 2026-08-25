/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.content.Context
import android.util.Base64
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.put
import okhttp3.Call
import okhttp3.Callback
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import java.io.IOException
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

open class AsrException(message: String, cause: Throwable? = null) : Exception(message, cause)

private class AsrNetworkException(message: String, cause: Throwable? = null) : AsrException(message, cause)

private class AsrHttpException(
    val code: Int,
    message: String,
) : AsrException(message)

/** Dispatches recorded audio to the selected provider's pay-as-you-go API. */
class AsrClient(private val context: Context) {
    suspend fun recognize(audio: RecordedAudio): String {
        val provider = AsrSettings.provider(context)
        val apiKey = AsrSettings.apiKey(context, provider)
            ?: throw AsrException("${provider.model} API Key is not configured")
        // Read and encode once so every retry uploads exactly the same recording.
        val encodedAudio = withContext(Dispatchers.IO) {
            if (!audio.file.isFile) throw AsrException("Recorded audio file is unavailable")
            val wav = audio.file.readBytes()
            if (wav.isEmpty()) throw AsrException("Recorded audio file is empty")
            Base64.encodeToString(wav, Base64.NO_WRAP)
        }

        var retries = 0
        while (true) {
            try {
                return when (provider) {
                    AsrSettings.Provider.MiMo -> recognizeMiMo(encodedAudio, apiKey)
                    AsrSettings.Provider.Hunyuan -> recognizeHunyuan(encodedAudio, apiKey)
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: AsrNetworkException) {
                retryOrThrow(error, retries)
                retries++
            } catch (error: AsrHttpException) {
                if (!error.isRetryable()) throw error
                retryOrThrow(error, retries)
                retries++
            }
        }
    }

    private suspend fun retryOrThrow(error: AsrException, retries: Int) {
        currentCoroutineContext().ensureActive()
        if (retries >= maxRetries) throw error
        delay(retryDelayMs * (retries + 1).toLong())
    }

    private fun AsrHttpException.isRetryable(): Boolean =
        code == 408 || code == 425 || code == 429 || code in 500..504

    private suspend fun recognizeMiMo(encodedAudio: String, apiKey: String): String {
        val provider = AsrSettings.Provider.MiMo
        val body = buildJsonObject {
            put("model", provider.model)
            put("messages", buildJsonArray {
                add(buildJsonObject {
                    put("role", "user")
                    put("content", buildJsonArray {
                        add(inputAudio(encodedAudio, includeDataUri = true))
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

    private suspend fun recognizeHunyuan(encodedAudio: String, apiKey: String): String {
        val provider = AsrSettings.Provider.Hunyuan
        val body = buildJsonObject {
            put("model", provider.model)
            put("data", encodedAudio)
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
    ): String = suspendCancellableCoroutine { continuation ->
        val request = Request.Builder()
            .url(provider.endpoint)
            .header("Accept", "application/json")
            .header(authHeader, authPrefix + apiKey)
            .post(requestBody.toRequestBody(jsonMediaType))
            .build()
        val call = httpClient.newCall(request)
        continuation.invokeOnCancellation { call.cancel() }
        call.enqueue(object : Callback {
            override fun onFailure(call: Call, e: IOException) {
                if (continuation.isActive) {
                    continuation.resumeWithException(
                        AsrNetworkException("Unable to contact ${provider.model}", e)
                    )
                }
            }

            override fun onResponse(call: Call, response: Response) {
                response.use {
                    try {
                        if (!response.isSuccessful) {
                            val errorText = runCatching { response.body.string() }.getOrDefault("")
                            val detail = errorText.take(300).takeIf { it.isNotBlank() }
                                ?.let { ": $it" }.orEmpty()
                            throw AsrHttpException(
                                response.code,
                                "${provider.model} request failed (${response.code})$detail"
                            )
                        }
                        val responseText = response.body.string()
                        if (continuation.isActive) continuation.resume(responseText)
                    } catch (error: Exception) {
                        if (continuation.isActive) {
                            continuation.resumeWithException(
                                when (error) {
                                    is AsrException -> error
                                    is IOException -> AsrNetworkException(
                                        "Unable to read ${provider.model} response",
                                        error
                                    )
                                    else -> AsrException("Unable to read ${provider.model} response", error)
                                }
                            )
                        }
                    }
                }
            }
        })
    }

    private fun inputAudio(encodedAudio: String, includeDataUri: Boolean) = buildJsonObject {
        put("type", "input_audio")
        put("input_audio", buildJsonObject {
            put("data", if (includeDataUri) "data:audio/wav;base64,$encodedAudio" else encodedAudio)
        })
    }

    private fun parseJson(response: String, model: String) = runCatching {
        Json.parseToJsonElement(response).jsonObject
    }.getOrElse { throw AsrException("$model returned invalid JSON") }

    companion object {
        private val jsonMediaType = "application/json; charset=utf-8".toMediaType()
        private const val requestTimeoutSeconds = 45L
        private const val maxRetries = 3
        private const val retryDelayMs = 500L
        private val httpClient = OkHttpClient.Builder()
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(requestTimeoutSeconds, TimeUnit.SECONDS)
            .writeTimeout(30, TimeUnit.SECONDS)
            .callTimeout(requestTimeoutSeconds, TimeUnit.SECONDS)
            .build()
    }

}
