/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.charset.StandardCharsets
import java.nio.file.Files
import java.nio.file.Path

/** Guards the timeout wiring without requiring Android networking or provider credentials. */
class AsrTimeoutContractTest {
    @Test
    fun sharedClientCannotOverrideTheUserLimitWithHiddenStageTimeouts() {
        val source = readClientSource()
        val builderStart = "private val httpClient = OkHttpClient.Builder()"
        assertTrue("The shared ASR client must be configured explicitly", source.contains(builderStart))
        val builder = source.substringAfter(builderStart).substringBefore(".build()")
        for (stage in listOf("connect", "read", "write")) {
            assertTrue(
                "$stage must not have an independent timeout shorter than the user's call limit",
                Regex("""\.${stage}Timeout\(0,\s*TimeUnit\.MILLISECONDS\)""")
                    .containsMatchIn(builder)
            )
        }
        assertFalse("Do not restore a hidden connection limit", source.contains("connectTimeoutSeconds"))
        assertFalse("The call limit is selected per attempt, not fixed on the shared client", builder.contains(".callTimeout("))
    }

    @Test
    fun everyAttemptUsesTheUserSelectedRequestDeadline() {
        val source = readClientSource()
        assertTrue(
            "The attempt limit must come from the user's setting",
            source.contains("val attemptTimeoutMs = AsrSettings.attemptTimeoutSeconds(context) * 1_000L")
        )
        assertTrue(
            "The HTTP call must use the passed attempt deadline",
            source.contains("call.timeout().timeout(timeoutMs, TimeUnit.MILLISECONDS)")
        )
        assertTrue(
            "Both providers must use the prepared request and the same attempt limit",
            source.contains("post(provider, request, attemptTimeoutMs, attempt)")
        )
    }

    @Test
    fun overallBudgetStillCancelsTheActiveNetworkCall() {
        val source = readClientSource()
        assertTrue(
            "The overall budget must still cap encoding, requests and retries",
            source.contains("withTimeoutOrNull(totalTimeoutMs)")
        )
        assertTrue(
            "Ending the overall budget must cancel the active network operation",
            source.contains("continuation.invokeOnCancellation { call.cancel() }")
        )
    }

    @Test
    fun requestPreparationAndParsingStayOnTheIoDispatcher() {
        val source = readClientSource()
        assertTrue(source.contains("): String = withContext(Dispatchers.IO) {"))
        assertTrue(source.contains("AsrHttpProtocol.request(provider, apiKey, base64, encoded.format)"))
        assertTrue(source.contains("AsrHttpProtocol.text(provider, response)"))
        assertTrue(source.contains("coroutineContext.ensureActive()"))
    }

    @Test
    fun retriesReuseThePreparedBodyAndDoNotHideExtraConnectionRetries() {
        val source = readClientSource()
        val prepare = source.indexOf("AsrHttpProtocol.request(")
        val retry = source.indexOf("recognizeWithRetries(provider, request,")
        assertTrue(prepare >= 0 && retry > prepare)
        assertEquals(1, Regex("AsrHttpProtocol\\.request\\(").findAll(source).count())
        assertTrue(source.contains(".retryOnConnectionFailure(false)"))
    }

    @Test
    fun recordingHasNoTemporaryFileRoundTrip() {
        val client = readClientSource()
        val recorder = readSource("AudioRecorder.kt")
        for (operation in listOf("createTempFile", "writeBytes(", "readBytes(")) {
            assertFalse("Unexpected disk operation: $operation", client.contains(operation) || recorder.contains(operation))
        }
        assertTrue(recorder.contains("return RecordedAudio(pcm, durationMs(active),"))
    }

    private fun readClientSource(): String = readSource("AsrClient.kt")

    private fun readSource(fileName: String): String {
        val relative = "org/fcitx/fcitx5/android/asr/$fileName"
        val start = Path.of(System.getProperty("user.dir") ?: ".").toAbsolutePath().normalize()
        val source = generateSequence(start) { it.parent }
            .flatMap { directory ->
                sequenceOf(
                    directory.resolve("app/src/main/java/$relative"),
                    directory.resolve("src/main/java/$relative"),
                )
            }
            .firstOrNull { Files.isRegularFile(it) }
            ?: error("Unable to locate ASR client source")
        return String(Files.readAllBytes(source), StandardCharsets.UTF_8)
    }
}
