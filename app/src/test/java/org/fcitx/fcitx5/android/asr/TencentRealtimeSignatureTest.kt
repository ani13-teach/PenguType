/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.asr

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.URI
import java.net.URLDecoder

class TencentRealtimeSignatureTest {
    // Deliberately fictional credentials; expected HMAC was calculated independently in Python.
    private val appId = "1234567890"
    private val secretKey = "not-a-real-secret+/?"
    private val parameters = TencentRealtimeProtocol.parameters(
        secretId = "AKID_TEST_ONLY",
        timestamp = 1_700_000_000L,
        nonce = 12_345_678,
        voiceId = "unit-test-voice",
    )
    private val canonical = "asr.cloud.tencent.com/asr/v2/1234567890?" +
        "engine_model_type=Hy-ASR-3.0-preview&expired=1700003600&nonce=12345678&" +
        "secretid=AKID_TEST_ONLY&timestamp=1700000000&voice_format=1&voice_id=unit-test-voice"

    @Test
    fun fixedHmacSha1VectorUsesHostAndPathWithoutSchemeOrHttpVerb() {
        assertEquals(canonical, TencentRealtimeProtocol.signatureInput(appId, parameters))
        assertEquals("M8T8dvUCJrXC6qrIGooysoi+1ng=", TencentRealtimeProtocol.signature(appId, secretKey, parameters))
    }

    @Test
    fun transportEncodesBase64SignatureOnlyAfterSigning() {
        val url = TencentRealtimeProtocol.signedUrl(appId, secretKey, parameters)
        assertEquals(
            "wss://$canonical&signature=M8T8dvUCJrXC6qrIGooysoi%2B1ng%3D",
            url,
        )
        assertEquals("wss", URI(url).scheme)
        assertFalse(url.contains("not-a-real-secret"))
    }

    @Test
    fun onlyRequiredParametersAndExactRequestedModelAreSent() {
        assertEquals(
            setOf("secretid", "timestamp", "expired", "nonce", "engine_model_type", "voice_id", "voice_format"),
            parameters.keys,
        )
        assertEquals("Hy-ASR-3.0-preview", parameters["engine_model_type"])
        assertEquals("1", parameters["voice_format"])
        assertFalse(parameters.containsKey("needvad"))
    }

    @Test
    fun signatureSortIsAsciiAndValuesRemainUnencoded() {
        val special = linkedMapOf("z" to "last", "a" to "space /+&=", "Z" to "first")
        assertEquals(
            "asr.cloud.tencent.com/asr/v2/$appId?Z=first&a=space /+&=&z=last",
            TencentRealtimeProtocol.signatureInput(appId, special),
        )
        assertEquals(
            TencentRealtimeProtocol.signature(appId, secretKey, special),
            TencentRealtimeProtocol.signature(appId, secretKey, special.entries.reversed().associate { it.toPair() }),
        )
        val url = TencentRealtimeProtocol.signedUrl(appId, secretKey, special)
        assertTrue(url.contains("a=space%20%2F%2B%26%3D"))
        val encodedSignature = URI(url).rawQuery.substringAfter("&signature=")
        assertEquals(
            TencentRealtimeProtocol.signature(appId, secretKey, special),
            URLDecoder.decode(encodedSignature, "UTF-8"),
        )
    }
}
