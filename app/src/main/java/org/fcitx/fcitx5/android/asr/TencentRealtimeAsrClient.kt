/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import okio.ByteString.Companion.toByteString
import java.security.SecureRandom
import java.util.UUID
import java.util.concurrent.TimeUnit

/**
 * One connection per instance, with no reconnect or model fallback. Callbacks may run on an
 * OkHttp/recorder thread; the controller must dispatch them to its main-thread session queue.
 * Connection/final-response deadlines belong to the controller, which cancels on timeout.
 */
class TencentRealtimeAsrClient(private val onEvent: (Event) -> Unit) {
    sealed interface Event {
        data object Ready : Event
        data class Partial(val index: Int, val text: String) : Event
        data class SentenceFinal(val index: Int, val text: String) : Event
        data object Completed : Event
        data class Failure(val message: String) : Event
    }

    private val lock = Any()
    private var started = false
    private var cancelled = false
    private var socket: WebSocket? = null
    private var protocol: TencentRealtimeProtocol? = null
    private var endSent = false
    private var audioBytes = 0L

    fun start(credentials: AsrSettings.TencentCredentials): Unit = synchronized(lock) {
        if (started || cancelled) return@synchronized
        started = true
        val voiceId = UUID.randomUUID().toString()
        protocol = TencentRealtimeProtocol(voiceId)
        if (!credentials.isValid()) {
            fail("Tencent realtime ASR credentials are incomplete or invalid")
            return@synchronized
        }
        val request = try {
            val parameters = TencentRealtimeProtocol.parameters(
                credentials.secretId,
                System.currentTimeMillis() / 1_000L,
                SecureRandom().nextInt(Int.MAX_VALUE - 1) + 1,
                voiceId,
            )
            Request.Builder().url(
                TencentRealtimeProtocol.signedUrl(credentials.appId, credentials.secretKey, parameters)
            ).build()
        } catch (_: Exception) {
            // Do not propagate exceptions containing the signed URL or credentials.
            fail("Unable to prepare realtime ASR connection")
            return@synchronized
        }
        try {
            socket = httpClient.newWebSocket(request, listener)
        } catch (_: Exception) {
            fail("Unable to connect to realtime ASR")
        }
    }

    /** The recorder supplies paced PCM frames (normally 6,400 bytes / 200 ms) and the tail. */
    fun sendAudio(pcm: ByteArray): Boolean = synchronized(lock) {
        val state = protocol ?: return@synchronized false
        val webSocket = socket ?: return@synchronized false
        if (cancelled || !state.isReady || state.isTerminal || endSent) return@synchronized false
        if (pcm.isEmpty()) return@synchronized true
        if (pcm.size % 2 != 0) {
            fail("Invalid PCM16 audio frame")
            return@synchronized false
        }
        if (audioBytes + pcm.size > maxAudioBytes) {
            fail("Hy-ASR-3.0-preview supports at most 60 seconds of audio")
            return@synchronized false
        }
        if (webSocket.queueSize() + pcm.size > maxQueuedBytes) {
            fail("Realtime ASR audio send queue is full")
            return@synchronized false
        }
        if (!webSocket.send(pcm.toByteString())) {
            fail("Unable to send realtime ASR audio")
            return@synchronized false
        }
        audioBytes += pcm.size
        true
    }

    /** Queued after the final PCM frame; wait for server final=1 before closing the connection. */
    fun finish(): Boolean = synchronized(lock) {
        val state = protocol ?: return@synchronized false
        val webSocket = socket ?: return@synchronized false
        if (cancelled || !state.isReady || state.isTerminal) return@synchronized false
        if (endSent) return@synchronized true
        if (webSocket.queueSize() + TencentRealtimeProtocol.endMessage.length > maxQueuedBytes) {
            fail("Realtime ASR audio send queue is full")
            return@synchronized false
        }
        if (!webSocket.send(TencentRealtimeProtocol.endMessage)) {
            fail("Unable to finish realtime ASR audio")
            return@synchronized false
        }
        endSent = true
        true
    }

    fun cancel(): Unit = synchronized(lock) {
        cancelled = true
        val state = protocol
        // Once final=1 initiated the normal close handshake, keep that handshake alive.
        if (state?.isTerminal != true) {
            state?.cancel()
            socket?.cancel()
            socket = null
        }
    }

    private val listener = object : WebSocketListener() {
        // onOpen is only a transport connection; Ready comes from validated Tencent code=0 JSON.
        override fun onMessage(webSocket: WebSocket, text: String): Unit = synchronized(lock) {
            if (socket !== webSocket || cancelled) return@synchronized
            val events = protocol?.accept(text).orEmpty()
            if (events.any { it is TencentRealtimeProtocol.Event.Completed }) {
                // Enqueue a normal close before notifying the controller, which may call cancel.
                webSocket.close(1000, "Completed")
            } else if (events.any { it is TencentRealtimeProtocol.Event.Failure }) {
                webSocket.cancel()
                socket = null
            }
            emit(events)
        }

        override fun onMessage(webSocket: WebSocket, bytes: ByteString): Unit = synchronized(lock) {
            if (socket === webSocket && !cancelled && protocol?.isTerminal == false) {
                fail("Invalid realtime ASR message")
            }
        }

        override fun onClosing(webSocket: WebSocket, code: Int, reason: String): Unit = synchronized(lock) {
            if (socket !== webSocket) return@synchronized
            val state = protocol
            if (!cancelled && state?.isTerminal == false) {
                emit(state.disconnected())
            }
            // Reply to the peer close even for a premature close, and never log its reason.
            webSocket.close(1000, null)
        }

        override fun onClosed(webSocket: WebSocket, code: Int, reason: String): Unit = synchronized(lock) {
            if (socket !== webSocket) return@synchronized
            socket = null
            if (!cancelled) emit(protocol?.disconnected().orEmpty())
        }

        override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?): Unit =
            synchronized(lock) {
                if (socket !== webSocket) return@synchronized
                socket = null
                // Throwable and HTTP bodies can contain the request URL; expose a fixed message.
                if (!cancelled) emit(protocol?.fail("Realtime ASR connection failed").orEmpty())
            }
    }

    private fun fail(message: String) {
        val events = protocol?.fail(message).orEmpty()
        socket?.cancel()
        socket = null
        if (!cancelled) emit(events)
    }

    /** Invoked under lock to preserve event order even when recorder and network threads race. */
    private fun emit(events: List<TencentRealtimeProtocol.Event>) {
        for (event in events) {
            if (cancelled) break
            onEvent(when (event) {
                TencentRealtimeProtocol.Event.Ready -> Event.Ready
                is TencentRealtimeProtocol.Event.Partial -> Event.Partial(event.index, event.text)
                is TencentRealtimeProtocol.Event.SentenceFinal -> Event.SentenceFinal(event.index, event.text)
                TencentRealtimeProtocol.Event.Completed -> Event.Completed
                is TencentRealtimeProtocol.Event.Failure -> Event.Failure(event.message)
            })
        }
    }

    companion object {
        const val maxQueuedBytes = 64L * 1_024L
        private const val maxAudioBytes = TencentRealtimeProtocol.maxDurationSeconds * 16_000L * 2L
        // Shared dispatcher and connection pool; successful sessions release via a close handshake.
        private val httpClient = OkHttpClient.Builder()
            .connectTimeout(8, TimeUnit.SECONDS)
            .readTimeout(0, TimeUnit.SECONDS)
            .retryOnConnectionFailure(false)
            .build()
    }
}
