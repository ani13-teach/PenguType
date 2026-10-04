/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.content.Context
import android.util.Base64
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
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
import okhttp3.EventListener
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import timber.log.Timber
import java.io.IOException
import java.io.InterruptedIOException
import java.net.InetSocketAddress
import java.net.Proxy
import java.util.Locale
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

open class AsrException(message: String, cause: Throwable? = null) : Exception(message, cause)

private class AsrNetworkException(message: String, cause: Throwable? = null) : AsrException(message, cause)

private class AsrHttpException(
    val code: Int,
    message: String,
) : AsrException(message)

/**
 * Where one HTTP attempt spent its time, fed by the network library while the call runs. Without
 * this a slow recognition can only report "slow"; with it the log can name the uplink, the server
 * or the retries. A stage that never ran stays null, which is how a reused connection shows up.
 */
private class AttemptTiming(private val bodyBytes: Int) : EventListener() {
    private var callStartedAt = 0L
    private var lookupStartedAt = 0L
    private var connectStartedAt = 0L
    private var connectedAt = 0L
    private var uploadStartedAt = 0L
    private var uploadEndedAt = 0L
    private var headersStartedAt = 0L
    private var bodyStartedAt = 0L
    private var bodyEndedAt = 0L

    override fun callStart(call: Call) {
        callStartedAt = System.currentTimeMillis()
    }

    override fun dnsStart(call: Call, domainName: String) {
        lookupStartedAt = System.currentTimeMillis()
    }

    override fun connectStart(call: Call, inetSocketAddress: InetSocketAddress, proxy: Proxy) {
        connectStartedAt = System.currentTimeMillis()
    }

    override fun connectEnd(
        call: Call,
        inetSocketAddress: InetSocketAddress,
        proxy: Proxy,
        protocol: Protocol?,
    ) {
        connectedAt = System.currentTimeMillis()
    }

    override fun connectFailed(
        call: Call,
        inetSocketAddress: InetSocketAddress,
        proxy: Proxy,
        protocol: Protocol?,
        ioe: IOException,
    ) {
        connectedAt = System.currentTimeMillis()
    }

    override fun requestBodyStart(call: Call) {
        uploadStartedAt = System.currentTimeMillis()
    }

    override fun requestBodyEnd(call: Call, byteCount: Long) {
        uploadEndedAt = System.currentTimeMillis()
    }

    override fun responseHeadersStart(call: Call) {
        headersStartedAt = System.currentTimeMillis()
    }

    override fun responseBodyStart(call: Call) {
        bodyStartedAt = System.currentTimeMillis()
    }

    override fun responseBodyEnd(call: Call, byteCount: Long) {
        bodyEndedAt = System.currentTimeMillis()
    }

    /** Name lookup, TCP and TLS in one number: what the signal and the route cost. */
    private val connectMs: Long?
        get() {
            val from = (connectStartedAt.takeIf { it != 0L } ?: lookupStartedAt).takeIf { it != 0L }
            val to = connectedAt.takeIf { it != 0L }
            return if (from == null || to == null) null else to - from
        }

    /** Pushing the recording out. On a thin uplink this is where a long wait comes from. */
    private val uploadMs: Long?
        get() = if (uploadStartedAt != 0L && uploadEndedAt != 0L) uploadEndedAt - uploadStartedAt else null

    /** Last byte out to first byte back: the queue plus the model's own work. */
    private val waitMs: Long?
        get() = if (uploadEndedAt != 0L && headersStartedAt != 0L) headersStartedAt - uploadEndedAt else null

    /** Reading the answer back. Tiny for a JSON reply, large when the server trickles it. */
    private val receiveMs: Long?
        get() = if (bodyStartedAt != 0L && bodyEndedAt != 0L) bodyEndedAt - bodyStartedAt else null

    /** Effective uplink in Mbps, or null when the body was small enough to never block on the socket. */
    private fun uploadMbps(): Double? {
        val ms = uploadMs ?: return null
        if (ms < 200L || bodyBytes <= 0) return null
        return bodyBytes * 8.0 / (ms / 1000.0) / 1_000_000.0
    }

    /** One line per attempt: the four stages, then a plain-language read of them. */
    fun describe(): String {
        val stages = listOf(
            "连网" to connectMs,
            "上传" to uploadMs,
            "等回复" to waitMs,
            "收结果" to receiveMs,
        )
        val total = System.currentTimeMillis() - callStartedAt
        val text = stages.joinToString(" ") { (name, ms) -> "$name=${ms?.let(::seconds) ?: "-"}" }
        return "$text 用时=${seconds(total)} → ${verdict(total, stages)}"
    }

    /**
     * What the numbers mean. Thresholds stay loose on purpose: a stage is only called out when it
     * is the slowest one and slow enough to be worth acting on.
     */
    private fun verdict(total: Long, stages: List<Pair<String, Long?>>): String {
        if (total < 1_500L) return "正常，够快"
        val worst = stages.filter { it.second != null }.maxByOrNull { it.second!! }
            ?: return "连接没建起来"
        val name = worst.first
        val ms = worst.second!!
        if (ms < 1_000L) return "时间散在几个阶段，无明显瓶颈"
        val share = ms * 100 / total.coerceAtLeast(1L)
        // A long recording takes a while to leave the phone even on a good uplink, so the rate says
        // more than the share: 2.4MB in 2s is fine, 2.4MB in 20s is not.
        val mbps = uploadMbps()
        val rate = mbps?.let { "%.1f".format(Locale.US, it) }
        return when (name) {
            "上传" -> when {
                rate == null -> "上传占 $share%"
                mbps!! < 2.0 -> "上传占 $share%，实测上行只有 $rate Mbps，网速慢"
                else -> "上传占 $share%，上行有 $rate Mbps，是录音本身长"
            }
            "等回复" -> "等回复占 $share%，服务端处理慢"
            "收结果" -> "收结果占 $share%，下行慢"
            else -> "连网占 $share%，信号或路由差"
        }
    }
}

/** Dispatches recorded audio to the selected provider's pay-as-you-go API. */
class AsrClient(private val context: Context) {
    suspend fun recognize(
        audio: RecordedAudio,
        provider: AsrSettings.Provider = AsrSettings.provider(context),
    ): String {
        if (provider == AsrSettings.Provider.TencentRealtime) {
            throw AsrException("Tencent realtime ASR requires a streaming session")
        }
        val apiKey = AsrSettings.apiKey(context, provider)
            ?: throw AsrException("${provider.model} API Key is not configured")
        // The user decides how long one recognition may take in total, waits included.
        val totalTimeoutMs = AsrSettings.retryTotalSeconds(context) * 1_000L
        return withTimeoutOrNull(totalTimeoutMs) {
            // Keep provider and credential fixed for the whole request and any retry, and read and
            // encode the audio once so every attempt uploads exactly the same recording.
            val encodedAudio = withContext(Dispatchers.IO) {
                if (!audio.file.isFile) throw AsrException("Recorded audio file is unavailable")
                val wav = audio.file.readBytes()
                if (wav.isEmpty()) throw AsrException("Recorded audio file is empty")
                Base64.encodeToString(wav, Base64.NO_WRAP)
            }
            recognizeWithRetries(provider, encodedAudio, audio.durationMs, apiKey)
        } ?: run {
            Timber.w("ASR 结束 失败 总上限 %s 已用光", seconds(totalTimeoutMs))
            throw AsrException("${provider.model} recognition timed out")
        }
    }

    private suspend fun recognizeWithRetries(
        provider: AsrSettings.Provider,
        encodedAudio: String,
        audioDurationMs: Long,
        apiKey: String,
    ): String {
        val maxAttempts = AsrSettings.retryCount(context) + 1
        val retryDelayMs = AsrSettings.retryIntervalSeconds(context) * 1_000L
        val attemptTimeoutMs = AsrSettings.attemptTimeoutSeconds(context) * 1_000L
        val totalTimeoutMs = AsrSettings.retryTotalSeconds(context) * 1_000L
        val startedAt = System.currentTimeMillis()
        fun elapsed() = seconds(System.currentTimeMillis() - startedAt)
        // Everything the wait depends on, in one line, before the first byte leaves the phone.
        Timber.i(
            "ASR 开始识别 model=%s 录音=%s 请求体=%s 单次上限=%s 最多尝试=%d次 重试间隔=%s 总上限=%s",
            provider.model,
            seconds(audioDurationMs),
            megabytes(encodedAudio.length),
            seconds(attemptTimeoutMs),
            maxAttempts,
            seconds(retryDelayMs),
            seconds(totalTimeoutMs),
        )
        var attempt = 0
        var waitedMs = 0L
        while (true) {
            attempt++
            try {
                val text = when (provider) {
                    AsrSettings.Provider.MiMo ->
                        recognizeMiMo(encodedAudio, apiKey, attemptTimeoutMs, attempt)
                    AsrSettings.Provider.Hunyuan ->
                        recognizeHunyuan(encodedAudio, apiKey, attemptTimeoutMs, attempt)
                    AsrSettings.Provider.TencentRealtime ->
                        throw AsrException("Tencent realtime ASR requires a streaming session")
                }
                Timber.i(
                    "ASR 结束 成功 尝试=%d次(重试%d次) 总用时=%s 其中重试等待=%s",
                    attempt, attempt - 1, elapsed(), seconds(waitedMs)
                )
                return text
            } catch (error: CancellationException) {
                Timber.i("ASR 打断 已进行=%s 已尝试=%d次", elapsed(), attempt)
                throw error
            } catch (error: AsrException) {
                // Whether to knock again is the user's call: the attempt count caps how often we
                // try, and the total time budget cuts the whole thing off once waiting is pointless.
                val retryable = error.isRetryable()
                if (retryable && attempt < maxAttempts) {
                    Timber.i(
                        "ASR 重试 第%d次失败，等 %s 再试（%s）",
                        attempt, seconds(retryDelayMs), error.message
                    )
                    waitedMs += retryDelayMs
                    delay(retryDelayMs)
                } else {
                    Timber.w(
                        "ASR 结束 失败 尝试=%d次(重试%d次) 总用时=%s 原因=%s",
                        attempt,
                        attempt - 1,
                        elapsed(),
                        if (retryable) "重试已用完：${error.message}" else "不重试的错误：${error.message}"
                    )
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

    private suspend fun recognizeMiMo(
        encodedAudio: String,
        apiKey: String,
        timeoutMs: Long,
        attempt: Int,
    ): String {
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
        val response = post(provider, apiKey, body, "api-key", timeoutMs, attempt)
        val root = parseJson(response, provider.model)
        return root["choices"]?.jsonArray?.firstOrNull()?.jsonObject
            ?.get("message")?.jsonObject?.get("content")?.jsonPrimitive?.contentOrNull
            ?.trim().orEmpty().ifEmpty { throw AsrException("MiMo did not return recognition text") }
    }

    private suspend fun recognizeHunyuan(
        encodedAudio: String,
        apiKey: String,
        timeoutMs: Long,
        attempt: Int,
    ): String {
        val provider = AsrSettings.Provider.Hunyuan
        val body = buildJsonObject {
            put("model", provider.model)
            put("data", encodedAudio)
            put("voice_encode_format", "wav")
        }.toString()
        val response = post(provider, apiKey, body, "Authorization", timeoutMs, attempt, "Bearer ")
        val root = parseJson(response, provider.model)
        return root["output"]?.jsonObject?.get("text")?.jsonPrimitive?.contentOrNull
            ?.trim().orEmpty().ifEmpty { throw AsrException("Hy ASR did not return recognition text") }
    }

    private suspend fun post(
        provider: AsrSettings.Provider,
        apiKey: String,
        requestBody: String,
        authHeader: String,
        timeoutMs: Long,
        attempt: Int,
        authPrefix: String = ""
    ): String = suspendCancellableCoroutine { continuation ->
        val request = Request.Builder()
            .url(provider.endpoint)
            .header("Accept", "application/json")
            .header(authHeader, authPrefix + apiKey)
            .post(requestBody.toRequestBody(jsonMediaType))
            .build()
        // A per-call client shares the pool and the route table of the shared one, and is the only
        // way to hand this attempt its own listener without a map from call to listener.
        val timing = AttemptTiming(requestBody.length)
        val call = httpClient.newBuilder().eventListener(timing).build().newCall(request)
        // One deadline covers connection, upload, waiting and reading the response. The shared
        // client has no independent stage timeouts that could cut this user-selected limit short.
        call.timeout().timeout(timeoutMs, TimeUnit.MILLISECONDS)
        continuation.invokeOnCancellation { call.cancel() }
        call.enqueue(object : Callback {
            override fun onFailure(call: Call, e: IOException) {
                if (continuation.isActive) {
                    val reason = if (e is InterruptedIOException) "timed out" else "is unreachable"
                    Timber.w(
                        "ASR 第%d次尝试 失败 原因=%s（%s） %s",
                        attempt, reason, e.javaClass.simpleName, timing.describe()
                    )
                    continuation.resumeWithException(
                        AsrNetworkException("${provider.model} $reason", e)
                    )
                }
            }

            override fun onResponse(call: Call, response: Response) {
                response.use {
                    if (!response.isSuccessful) {
                        val errorText = runCatching { response.body.string() }.getOrDefault("")
                        if (continuation.isActive) {
                            Timber.w(
                                "ASR 第%d次尝试 失败 HTTP=%d 响应=%s %s",
                                attempt, response.code, errorText.take(200), timing.describe()
                            )
                            val detail = errorText.take(300).takeIf { it.isNotBlank() }
                                ?.let { ": $it" }.orEmpty()
                            continuation.resumeWithException(
                                AsrHttpException(
                                    response.code,
                                    "${provider.model} request failed (${response.code})$detail"
                                )
                            )
                        }
                        return
                    }
                    val responseText = try {
                        response.body.string()
                    } catch (error: Exception) {
                        if (continuation.isActive) {
                            Timber.w(
                                "ASR 第%d次尝试 收不到回复 %s（%s） %s",
                                attempt, error.message, error.javaClass.simpleName, timing.describe()
                            )
                            continuation.resumeWithException(
                                if (error is IOException) AsrNetworkException(
                                    "Unable to read ${provider.model} response",
                                    error
                                )
                                else AsrException("Unable to read ${provider.model} response", error)
                            )
                        }
                        return
                    }
                    if (continuation.isActive) {
                        Timber.i(
                            "ASR 第%d次尝试 成功 HTTP=%d %s",
                            attempt, response.code, timing.describe()
                        )
                        continuation.resume(responseText)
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
        private val httpClient = OkHttpClient.Builder()
            // Zero disables stage-specific deadlines, not the per-call or overall time limit.
            .connectTimeout(0, TimeUnit.MILLISECONDS)
            .readTimeout(0, TimeUnit.MILLISECONDS)
            .writeTimeout(0, TimeUnit.MILLISECONDS)
            .build()
    }

}

private fun seconds(ms: Long) = "%.1fs".format(Locale.US, ms / 1000.0)

private fun megabytes(bytes: Int) = "%.2fMB".format(Locale.US, bytes / 1024.0 / 1024.0)
