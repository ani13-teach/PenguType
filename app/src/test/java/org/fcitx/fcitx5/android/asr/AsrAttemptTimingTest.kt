/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import okhttp3.Connection
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Request
import okhttp3.Response
import org.junit.Assert.*
import org.junit.Test
import java.io.IOException
import java.lang.reflect.Proxy
import java.net.InetAddress
import java.net.InetSocketAddress

class AsrAttemptTimingTest {
    private val call = OkHttpClient().newCall(Request.Builder().url("http://127.0.0.1/").build())
    private val address = InetSocketAddress("127.0.0.1", 80)
    private val direct = java.net.Proxy.NO_PROXY
    private val pooled = Proxy.newProxyInstance(Connection::class.java.classLoader,
        arrayOf(Connection::class.java)) { _, _, _ -> null } as Connection
    private var nanos = 0L
    private fun advance(ms: Long) { nanos += ms * 1_000_000 }
    private fun timing(bytes: Long = 125_000) = AsrAttemptTiming(bytes) { nanos }

    @Test fun dnsConnectionTlsUploadWaitAndReceiveAreMeasuredSeparately() {
        val timing = timing()
        timing.callStart(call)
        advance(10)
        timing.dnsStart(call, "example.test")
        advance(100)
        timing.dnsEnd(call, "example.test", listOf(InetAddress.getLoopbackAddress()))
        timing.connectStart(call, address, direct)
        advance(50)
        timing.secureConnectStart(call)
        advance(150)
        timing.secureConnectEnd(call, null)
        timing.connectEnd(call, address, direct, Protocol.HTTP_1_1)
        timing.connectionAcquired(call, pooled)
        timing.requestBodyStart(call)
        advance(1_000)
        timing.requestBodyEnd(call, 125_000)
        advance(2_000)
        timing.responseHeadersStart(call)
        advance(10)
        timing.responseHeadersEnd(call, response())
        timing.responseBodyStart(call)
        advance(100)
        timing.responseBodyEnd(call, 30)
        timing.callEnd(call)
        val log = timing.describe()
        for (part in listOf("调度=0.010s", "DNS=0.100s", "连接=0.200s", "TLS=0.150s",
            "上传=1.000s", "等响应=2.000s", "响应头=0.010s", "收结果=0.100s",
            "写出速率=1.000Mbps", "完整写出字节=125000", "接收字节=30", "连接状态=新建")) {
            assertTrue("Missing $part in $log", log.contains(part))
        }
    }

    @Test fun uploadFailureStillShowsTimeAndDoesNotInventThroughput() {
        val timing = timing()
        timing.callStart(call)
        timing.connectionAcquired(call, pooled)
        timing.requestBodyStart(call)
        advance(3_000)
        timing.callFailed(call, IOException("failed"))
        advance(9_000)
        val log = timing.describe()
        assertTrue(log.contains("上传=3.000s(未完成)"))
        assertTrue(log.contains("用时=3.000s"))
        assertTrue(log.contains("写出速率=-"))
        assertTrue(log.contains("完整写出字节=0"))
        assertFalse(log.contains("连接没建起来"))
        assertFalse(log.contains("网速慢"))
    }

    @Test fun cancellationWhileWaitingReportsUnfinishedWait() {
        val timing = timing()
        timing.callStart(call)
        timing.connectionAcquired(call, pooled)
        timing.requestBodyStart(call)
        advance(100)
        timing.requestBodyEnd(call, 125_000)
        advance(2_000)
        timing.callFailed(call, IOException("cancelled"))
        val log = timing.describe()
        assertTrue(log.contains("等响应=2.000s(未完成)"))
        assertTrue(log.contains("写出速率=-"))
        assertTrue(log.contains("连接状态=复用"))
    }

    @Test fun reusedConnectionDoesNotReportDnsOrHandshake() {
        val timing = timing()
        timing.callStart(call)
        advance(12)
        timing.connectionAcquired(call, pooled)
        val log = timing.describe()
        assertTrue(log.contains("调度=0.012s"))
        assertTrue(log.contains("DNS=- 连接=- TLS=- 连接状态=复用"))
    }

    @Test fun repeatedUploadsAccumulateBytesAndElapsedTime() {
        val timing = timing(10)
        timing.callStart(call)
        repeat(2) {
            timing.requestBodyStart(call)
            advance(500)
            timing.requestBodyEnd(call, 10)
            advance(100)
            timing.responseHeadersStart(call)
            timing.responseHeadersEnd(call, response())
        }
        val log = timing.describe()
        assertTrue(log.contains("上传=1.000s"))
        assertTrue(log.contains("等响应=0.200s"))
        assertTrue(log.contains("完整写出字节=20"))
        assertTrue(log.contains("完整上传次数=2"))
    }

    @Test fun dnsFailureIsNotHiddenByAbsentConnectEvent() {
        val timing = timing()
        timing.callStart(call)
        timing.dnsStart(call, "example.test")
        advance(750)
        timing.callFailed(call, IOException("dns failure"))
        assertTrue(timing.describe().contains("DNS=0.750s(未完成)"))
        assertTrue(timing.describe().contains("连接状态=未取得"))
    }

    private fun response() = Response.Builder().request(call.request()).protocol(Protocol.HTTP_1_1)
        .code(200).message("OK").build()
}
