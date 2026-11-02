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
import kotlinx.coroutines.withTimeoutOrNull
import okhttp3.Call
import okhttp3.Callback
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import timber.log.Timber
import java.io.IOException
import java.io.InterruptedIOException
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

open class AsrException(message: String, cause: Throwable? = null) : Exception(message, cause)
private class AsrNetworkException(message: String, cause: Throwable? = null) : AsrException(message, cause)
private class AsrHttpException(val code: Int, message: String) : AsrException(message)

/** Encoding, JSON construction, response parsing and retries stay off the editor's main thread. */
class AsrClient(private val context: Context) {
    suspend fun recognize(
        audio: RecordedAudio,
        provider: AsrSettings.Provider = AsrSettings.provider(context),
    ): String = withContext(Dispatchers.IO) {
        if (provider == AsrSettings.Provider.TencentRealtime) {
            throw AsrException("Tencent realtime ASR requires a streaming session")
        }
        val apiKey = AsrSettings.apiKey(context, provider)
            ?: throw AsrException("${provider.model} API Key is not configured")
        val totalTimeoutMs = AsrSettings.retryTotalSeconds(context) * 1_000L
        val startedAt = System.nanoTime()
        return@withContext withTimeoutOrNull(totalTimeoutMs) {
            val coroutineContext = currentCoroutineContext()
            val encodeStartedAt = System.nanoTime()
            val encoded = AsrAudioEncoder(onFallback = { reason ->
                Timber.w("ASR 编码回退 format=wav error=%s", reason)
            }).encode(audio.pcm) { coroutineContext.ensureActive() }
            val encodeMs = elapsedMs(encodeStartedAt)
            val bodyStartedAt = System.nanoTime()
            val base64 = Base64.encodeToString(encoded.bytes, Base64.NO_WRAP)
            coroutineContext.ensureActive()
            val request = AsrHttpProtocol.request(provider, apiKey, base64, encoded.format)
            coroutineContext.ensureActive()
            Timber.i(
                "ASR 本地处理 停录=%s 编码=%s 请求构建=%s format=%s PCM字节=%d 音频字节=%d 请求字节=%d",
                formatAsrDuration(audio.stopDurationMs), formatAsrDuration(encodeMs),
                formatAsrDuration(elapsedMs(bodyStartedAt)), encoded.format.wireName,
                audio.pcm.size, encoded.bytes.size, request.body!!.contentLength(),
            )
            recognizeWithRetries(provider, request, audio.durationMs, startedAt)
        } ?: run {
            Timber.w("ASR 结束 失败 总上限=%s 已用时=%s", formatAsrDuration(totalTimeoutMs), formatAsrDuration(elapsedMs(startedAt)))
            throw AsrException("${provider.model} recognition timed out")
        }
    }

    private suspend fun recognizeWithRetries(
        provider: AsrSettings.Provider,
        request: Request,
        audioDurationMs: Long,
        startedAt: Long,
    ): String {
        val maxAttempts = AsrSettings.retryCount(context) + 1
        val retryDelayMs = AsrSettings.retryIntervalSeconds(context) * 1_000L
        val attemptTimeoutMs = AsrSettings.attemptTimeoutSeconds(context) * 1_000L
        val totalTimeoutMs = AsrSettings.retryTotalSeconds(context) * 1_000L
        Timber.i(
            "ASR 开始识别 model=%s 录音=%s 请求字节=%d 单次上限=%s 最多尝试=%d次 重试间隔=%s 总上限=%s",
            provider.model, formatAsrDuration(audioDurationMs), request.body!!.contentLength(),
            formatAsrDuration(attemptTimeoutMs), maxAttempts,
            formatAsrDuration(retryDelayMs), formatAsrDuration(totalTimeoutMs),
        )
        var attempt = 0
        var waitedMs = 0L
        while (true) {
            attempt++
            try {
                val response = post(provider, request, attemptTimeoutMs, attempt)
                val parseStartedAt = System.nanoTime()
                val text = AsrHttpProtocol.text(provider, response)
                Timber.i(
                    "ASR 结束 成功 尝试=%d次 重试等待=%s 解析=%s 总用时=%s",
                    attempt, formatAsrDuration(waitedMs), formatAsrDuration(elapsedMs(parseStartedAt)),
                    formatAsrDuration(elapsedMs(startedAt)),
                )
                return text
            } catch (error: CancellationException) {
                Timber.i("ASR 打断 已用时=%s 已尝试=%d次", formatAsrDuration(elapsedMs(startedAt)), attempt)
                throw error
            } catch (error: AsrException) {
                if (error.isRetryable() && attempt < maxAttempts) {
                    Timber.i("ASR 重试 已尝试=%d次 等待=%s 原因=%s", attempt, formatAsrDuration(retryDelayMs), error.message)
                    val waitStartedAt = System.nanoTime()
                    delay(retryDelayMs)
                    waitedMs += elapsedMs(waitStartedAt)
                } else {
                    Timber.w("ASR 结束 失败 尝试=%d次 总用时=%s 原因=%s", attempt, formatAsrDuration(elapsedMs(startedAt)), error.message)
                    throw error
                }
            }
        }
    }

    private fun AsrException.isRetryable(): Boolean = when (this) {
        is AsrNetworkException -> true
        is AsrHttpException -> code == 408 || code == 425 || code == 429 || code in 500..504
        else -> false
    }

    private suspend fun post(
        provider: AsrSettings.Provider,
        request: Request,
        timeoutMs: Long,
        attempt: Int,
    ): String = suspendCancellableCoroutine { continuation ->
        val timing = AsrAttemptTiming(request.body!!.contentLength())
        // newBuilder shares the dispatcher's pool; only the event listener is per attempt.
        val call = httpClient.newBuilder().eventListener(timing).build().newCall(request)
        call.timeout().timeout(timeoutMs, TimeUnit.MILLISECONDS)
        continuation.invokeOnCancellation { call.cancel() }
        call.enqueue(object : Callback {
            override fun onFailure(call: Call, e: IOException) {
                val reason = when {
                    e is InterruptedIOException -> "timed out"
                    call.isCanceled() -> "cancelled"
                    else -> "network error"
                }
                Timber.w("ASR 第%d次尝试 失败 原因=%s error=%s %s", attempt, reason, e.javaClass.simpleName, timing.describe())
                if (continuation.isActive) {
                    continuation.resumeWithException(AsrNetworkException("${provider.model} request failed ($reason)", e))
                }
            }

            override fun onResponse(call: Call, response: Response) {
                response.use {
                    if (!response.isSuccessful) {
                        // Close without logging a body that may echo audio or credentials.
                        Timber.w("ASR 第%d次尝试 失败 HTTP=%d %s", attempt, response.code, timing.describe())
                        if (continuation.isActive) {
                            continuation.resumeWithException(
                                AsrHttpException(response.code, "${provider.model} request failed (${response.code})")
                            )
                        }
                        return
                    }
                    val responseText = try {
                        response.body.string()
                    } catch (error: Exception) {
                        Timber.w("ASR 第%d次尝试 读取失败 error=%s %s", attempt, error.javaClass.simpleName, timing.describe())
                        if (continuation.isActive) {
                            continuation.resumeWithException(
                                if (error is IOException) AsrNetworkException("Unable to read ${provider.model} response", error)
                                else AsrException("Unable to read ${provider.model} response", error)
                            )
                        }
                        return
                    }
                    Timber.i("ASR 第%d次尝试 完成 HTTP=%d %s", attempt, response.code, timing.describe())
                    if (continuation.isActive) continuation.resume(responseText)
                }
            }
        })
    }

    companion object {
        private val httpClient = OkHttpClient.Builder()
            // Explicit application retries own the retry count and the overall time budget.
            .retryOnConnectionFailure(false)
            .connectTimeout(0, TimeUnit.MILLISECONDS)
            .readTimeout(0, TimeUnit.MILLISECONDS)
            .writeTimeout(0, TimeUnit.MILLISECONDS)
            .build()
    }
}

internal fun elapsedMs(startedAt: Long): Long = (System.nanoTime() - startedAt) / 1_000_000
