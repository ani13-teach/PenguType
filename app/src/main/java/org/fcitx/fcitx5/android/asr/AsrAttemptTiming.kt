/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import okhttp3.Call
import okhttp3.Connection
import okhttp3.EventListener
import okhttp3.Handshake
import okhttp3.Protocol
import java.io.IOException
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.util.Locale

/** Monotonic, observed stage durations. Active stages remain visible on failure/cancellation. */
internal class AsrAttemptTiming(
    private val bodyBytes: Long,
    private val now: () -> Long = System::nanoTime,
) : EventListener() {
    private class Stage {
        var startedAt: Long? = null
        var elapsed = 0L
        var seen = false
        fun start(at: Long) {
            if (startedAt != null) return
            seen = true
            startedAt = at
        }
        fun end(at: Long) {
            startedAt?.let { elapsed += (at - it).coerceAtLeast(0L) }
            startedAt = null
        }
        fun nanos(at: Long) = elapsed + (startedAt?.let { (at - it).coerceAtLeast(0L) } ?: 0L)
        fun describe(at: Long): String = if (!seen) "-" else
            formatAsrDuration(nanos(at) / 1_000_000) + if (startedAt != null) "(未完成)" else ""
    }

    private val dns = Stage()
    private val connect = Stage()
    private val tls = Stage()
    private val upload = Stage()
    private val wait = Stage()
    private val headers = Stage()
    private val receive = Stage()
    private var startedAt: Long? = null
    private var endedAt: Long? = null
    private var acquiredAt: Long? = null
    private var connectCount = 0
    private var completedUploads = 0
    private var sentBytes = 0L
    private var receivedBytes = 0L

    @Synchronized override fun callStart(call: Call) { startedAt = now() }
    @Synchronized override fun callEnd(call: Call) { endedAt = now() }
    @Synchronized override fun callFailed(call: Call, ioe: IOException) { endedAt = now() }
    @Synchronized override fun dnsStart(call: Call, domainName: String) { dns.start(now()) }
    @Synchronized override fun dnsEnd(call: Call, domainName: String, inetAddressList: List<InetAddress>) { dns.end(now()) }
    @Synchronized override fun connectStart(call: Call, inetSocketAddress: InetSocketAddress, proxy: Proxy) {
        connectCount++
        connect.start(now())
    }
    @Synchronized override fun connectEnd(call: Call, inetSocketAddress: InetSocketAddress, proxy: Proxy, protocol: Protocol?) {
        connect.end(now())
    }
    @Synchronized override fun connectFailed(call: Call, inetSocketAddress: InetSocketAddress, proxy: Proxy, protocol: Protocol?, ioe: IOException) {
        // Preserve a failed TLS handshake as incomplete instead of calling it successful.
        connect.end(now())
    }
    @Synchronized override fun secureConnectStart(call: Call) { tls.start(now()) }
    @Synchronized override fun secureConnectEnd(call: Call, handshake: Handshake?) { tls.end(now()) }
    @Synchronized override fun connectionAcquired(call: Call, connection: Connection) {
        if (acquiredAt == null) acquiredAt = now()
    }
    @Synchronized override fun requestBodyStart(call: Call) { upload.start(now()) }
    @Synchronized override fun requestBodyEnd(call: Call, byteCount: Long) {
        val at = now()
        upload.end(at)
        completedUploads++
        sentBytes += byteCount
        wait.start(at)
    }
    @Synchronized override fun responseHeadersStart(call: Call) {
        val at = now()
        wait.end(at)
        headers.start(at)
    }
    @Synchronized override fun responseHeadersEnd(call: Call, response: okhttp3.Response) { headers.end(now()) }
    @Synchronized override fun responseBodyStart(call: Call) { receive.start(now()) }
    @Synchronized override fun responseBodyEnd(call: Call, byteCount: Long) {
        receive.end(now())
        receivedBytes += byteCount
    }

    @Synchronized fun describe(): String {
        val at = endedAt ?: now()
        val from = startedAt ?: at
        val scheduled = ((acquiredAt ?: at) - from - dns.nanos(at) - connect.nanos(at)).coerceAtLeast(0L)
        val rate = if (upload.startedAt == null && completedUploads > 0 && upload.elapsed >= 200_000_000L) {
            String.format(Locale.US, "%.3fMbps", sentBytes * 8.0 * 1_000.0 / upload.elapsed)
        } else "-"
        val connection = when {
            acquiredAt == null -> "未取得"
            connectCount == 0 -> "复用"
            else -> "新建"
        }
        return "调度=${formatAsrDuration(scheduled / 1_000_000)} DNS=${dns.describe(at)} " +
            "连接=${connect.describe(at)} TLS=${tls.describe(at)} 连接状态=$connection " +
            "上传=${upload.describe(at)} 等响应=${wait.describe(at)} 响应头=${headers.describe(at)} " +
            "收结果=${receive.describe(at)} 请求字节=$bodyBytes 完整写出字节=$sentBytes " +
            "完整上传次数=$completedUploads 接收字节=$receivedBytes 写出速率=$rate " +
            "用时=${formatAsrDuration((at - from).coerceAtLeast(0L) / 1_000_000)}"
    }
}

internal fun formatAsrDuration(ms: Long): String = String.format(Locale.US, "%.3fs", ms / 1_000.0)
