/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** ASR provider configuration. All providers use their public pay-as-you-go endpoint. */
object AsrSettings {
    enum class Provider(val model: String, val endpoint: String, val credentialGroup: String) {
        MiMo(
            "mimo-v2.5-asr",
            "https://api.xiaomimimo.com/v1/chat/completions",
            "mimo"
        ),
        Hunyuan(
            "hy-asr-3.0-preview",
            "https://tokenhub.tencentmaas.com/v1/wand/asrproxy/sync_transcribe",
            "hunyuan"
        ),
        TencentRealtime(
            TencentRealtimeProtocol.engineModelType,
            TencentRealtimeProtocol.endpoint,
            "tencent_realtime"
        ),
    }

    data class TencentCredentials(val appId: String, val secretId: String, val secretKey: String) {
        fun isValid(): Boolean = appId.matches(Regex("[1-9][0-9]*")) &&
            secretId.isNotBlank() && secretId.none { it.isWhitespace() || it.isISOControl() } &&
            secretKey.isNotBlank() && secretKey.none { it.isWhitespace() || it.isISOControl() }
    }

    private const val tencentAppIdKey = "asr_tencent_realtime_app_id"
    private const val tencentSecretIdKey = "asr_tencent_realtime_secret_id"
    private const val tencentSecretKeyKey = "asr_tencent_realtime_secret_key_encrypted"

    private const val enabledKey = "mimo_asr_enabled" // Keep the old key for seamless migration.
    private const val providerKey = "asr_provider"
    private const val encryptedKeyPrefix = "asr_api_key_encrypted_"
    private const val legacyEncryptedApiKey = "mimo_asr_api_key_encrypted"
    private const val keyAlias = "fcitx5-android-mimo-asr-key"
    private const val ivSize = 12
    private const val tagSizeBits = 128

    fun enabled(context: Context): Boolean =
        prefs(context).getBoolean(enabledKey, true)

    fun setEnabled(context: Context, enabled: Boolean) {
        prefs(context).edit { putBoolean(enabledKey, enabled) }
    }

    fun provider(context: Context): Provider {
        val raw = prefs(context).getString(providerKey, Provider.MiMo.name)
        return runCatching { Provider.valueOf(raw.orEmpty()) }.getOrDefault(Provider.MiMo)
    }

    fun setProvider(context: Context, provider: Provider) {
        prefs(context).edit { putString(providerKey, provider.name) }
    }

    fun apiKey(context: Context, provider: Provider = provider(context)): String? {
        if (provider == Provider.TencentRealtime) return null
        val preferences = prefs(context)
        val encoded = preferences.getString(encryptedKeyPrefix + provider.credentialGroup, null)
        if (encoded != null) return decrypt(encoded)
        if (provider != Provider.MiMo) return null
        val legacyEncoded = preferences.getString(legacyEncryptedApiKey, null) ?: return null
        return decrypt(legacyEncoded)
    }

    fun setApiKey(context: Context, apiKey: String, provider: Provider = provider(context)) {
        require(provider != Provider.TencentRealtime) { "Realtime ASR requires Tencent credentials" }
        val key = encryptedKeyPrefix + provider.credentialGroup
        val normalized = apiKey.trim()
        prefs(context).edit {
            if (normalized.isEmpty()) remove(key)
            else putString(key, encrypt(normalized))
            if (provider == Provider.MiMo) remove(legacyEncryptedApiKey)
        }
    }

    fun tencentAppId(context: Context): String =
        prefs(context).getString(tencentAppIdKey, null).orEmpty()

    fun tencentSecretId(context: Context): String =
        prefs(context).getString(tencentSecretIdKey, null).orEmpty()

    fun tencentSecretKey(context: Context): String? =
        prefs(context).getString(tencentSecretKeyKey, null)?.let(::decrypt)

    fun setTencentAppId(context: Context, value: String) {
        prefs(context).edit { putString(tencentAppIdKey, value.trim()) }
    }

    fun setTencentSecretId(context: Context, value: String) {
        prefs(context).edit { putString(tencentSecretIdKey, value.trim()) }
    }

    fun setTencentSecretKey(context: Context, value: String) {
        val normalized = value.trim()
        val encrypted = normalized.takeIf { it.isNotEmpty() }?.let(::encrypt)
        prefs(context).edit {
            if (encrypted == null) remove(tencentSecretKeyKey)
            else putString(tencentSecretKeyKey, encrypted)
        }
    }

    /** Snapshot all three fields; incomplete or undecryptable configuration cannot start a stream. */
    fun tencentCredentials(context: Context): TencentCredentials? = TencentCredentials(
        tencentAppId(context), tencentSecretId(context), tencentSecretKey(context).orEmpty()
    ).takeIf { it.isValid() }

    fun isConfigured(context: Context, provider: Provider = provider(context)): Boolean =
        when (provider) {
            Provider.TencentRealtime -> tencentCredentials(context) != null
            Provider.MiMo, Provider.Hunyuan -> !apiKey(context, provider).isNullOrBlank()
        }

    // Retry policy. The settings screen persists these keys itself, so they are public and both
    // sides read the bounds and the defaults from here instead of keeping their own copies.
    const val attemptTimeoutSecondsKey = "asr_attempt_timeout_seconds"
    const val retryCountKey = "asr_retry_count"
    const val retryIntervalSecondsKey = "asr_retry_interval_seconds"
    const val retryTotalSecondsKey = "asr_retry_total_seconds"

    const val minAttemptTimeoutSeconds = 5
    const val maxAttemptTimeoutSeconds = 60
    const val minRetryCount = 0
    const val maxRetryCount = 5
    const val minRetryIntervalSeconds = 1
    const val maxRetryIntervalSeconds = 10
    const val minRetryTotalSeconds = 10
    const val maxRetryTotalSeconds = 120

    const val defaultAttemptTimeoutSeconds = 20
    const val defaultRetryCount = 1
    const val defaultRetryIntervalSeconds = 1
    const val defaultRetryTotalSeconds = 20

    /** How long a single request may take, uploading the recording included. */
    fun attemptTimeoutSeconds(context: Context): Int = prefs(context)
        .getInt(attemptTimeoutSecondsKey, defaultAttemptTimeoutSeconds)
        .coerceIn(minAttemptTimeoutSeconds, maxAttemptTimeoutSeconds)

    /** How many extra attempts a failed recognition may make. */
    fun retryCount(context: Context): Int = prefs(context)
        .getInt(retryCountKey, defaultRetryCount)
        .coerceIn(minRetryCount, maxRetryCount)

    /** How long to wait before an extra attempt. */
    fun retryIntervalSeconds(context: Context): Int = prefs(context)
        .getInt(retryIntervalSecondsKey, defaultRetryIntervalSeconds)
        .coerceIn(minRetryIntervalSeconds, maxRetryIntervalSeconds)

    /** Upper bound for one recognition, extra attempts and waits included. */
    fun retryTotalSeconds(context: Context): Int = prefs(context)
        .getInt(retryTotalSecondsKey, defaultRetryTotalSeconds)
        .coerceIn(minRetryTotalSeconds, maxRetryTotalSeconds)

    private fun prefs(context: Context) = PreferenceManager.getDefaultSharedPreferences(context)

    private fun encrypt(value: String): String {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, secretKey())
        val encrypted = cipher.iv + cipher.doFinal(value.encodeToByteArray())
        return Base64.encodeToString(encrypted, Base64.NO_WRAP)
    }

    private fun decrypt(encoded: String): String? = runCatching {
        val all = Base64.decode(encoded, Base64.NO_WRAP)
        require(all.size > ivSize) { "Invalid encrypted API key" }
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(
            Cipher.DECRYPT_MODE,
            secretKey(),
            GCMParameterSpec(tagSizeBits, all.copyOfRange(0, ivSize))
        )
        cipher.doFinal(all.copyOfRange(ivSize, all.size)).decodeToString()
    }.getOrNull()?.takeIf { it.isNotBlank() }

    private fun secretKey(): SecretKey {
        val keyStore = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (keyStore.getKey(keyAlias, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(
                KeyGenParameterSpec.Builder(
                    keyAlias,
                    KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT
                )
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .setRandomizedEncryptionRequired(true)
                    .build()
            )
            generateKey()
        }
    }
}
