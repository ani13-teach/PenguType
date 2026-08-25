/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.core.data

import java.nio.ByteBuffer
import java.nio.charset.CharacterCodingException
import java.nio.charset.CodingErrorAction
import java.nio.charset.StandardCharsets
import java.security.MessageDigest

/**
 * Pure logic for merging one versioned custom-phrase template into a user file.
 *
 * The caller owns all file IO. [existingCustomPhraseBytes] is null when the target
 * file does not exist; an empty byte array represents an existing empty file.
 */
object CustomPhraseDefaultsMerger {

    data class MergeResult(
        val shouldWriteCustomPhrase: Boolean,
        val mergedCustomPhraseBytes: ByteArray,
        val markerContent: String,
        val shouldWriteMarker: Boolean,
    ) {
        val mergedCustomPhraseText: String
            get() = String(mergedCustomPhraseBytes, StandardCharsets.UTF_8)
    }

    class InvalidTemplateException(message: String, cause: Throwable? = null) :
        IllegalArgumentException(message, cause)

    /**
     * Merge one template. A malformed non-comment line throws before producing a
     * partial result, allowing the caller to isolate this template's failure.
     */
    fun merge(
        templateBytes: ByteArray,
        existingCustomPhraseBytes: ByteArray?,
        previousMarkerBytes: ByteArray?,
        sectionName: String,
    ): MergeResult {
        val templateText = decodeUtf8(templateBytes, "Template")
        val entries = parseTemplateEntries(templateText)
        val templateHash = sha256Hex(templateBytes)
        val previousMarkerText = previousMarkerBytes?.let { String(it, StandardCharsets.UTF_8) }
        val existingText = existingCustomPhraseBytes?.let {
            decodeUtf8(it, "Existing customphrase")
        } ?: ""

        // A marker only short-circuits when the target is still present. If the
        // target disappeared, it must be rebuilt even when the template is unchanged.
        if (existingCustomPhraseBytes != null && markerHash(previousMarkerText) == templateHash) {
            return MergeResult(
                shouldWriteCustomPhrase = false,
                mergedCustomPhraseBytes = existingCustomPhraseBytes,
                markerContent = previousMarkerText.orEmpty(),
                shouldWriteMarker = false,
            )
        }

        // A missing target is a fresh merge, even if a stale marker remains. This
        // prevents the marker from suppressing all defaults in a newly-created file.
        val previousDefaults = if (existingCustomPhraseBytes == null) {
            emptySet()
        } else {
            previousMarkerText
                .orEmpty()
                .lineSequence()
                .drop(1)
                .mapNotNull(::parseIdentity)
                .toSet()
        }
        val existingIdentities = existingText.lineSequence()
            .mapNotNull(::parseIdentity)
            .toMutableSet()
        val additions = entries.filter { entry ->
            if (entry.identity in previousDefaults) return@filter false
            existingIdentities.add(entry.identity)
        }

        val mergedBytes = if (additions.isEmpty()) {
            existingCustomPhraseBytes ?: ByteArray(0)
        } else {
            appendEntries(existingText, additions, sectionName)
                .toByteArray(StandardCharsets.UTF_8)
        }
        val markerContent = buildMarkerContent(templateHash, entries)

        return MergeResult(
            shouldWriteCustomPhrase = additions.isNotEmpty(),
            mergedCustomPhraseBytes = mergedBytes,
            markerContent = markerContent,
            shouldWriteMarker = markerContent != previousMarkerText,
        )
    }

    private data class Entry(
        val rawLine: String,
        val identity: Identity,
    )

    private data class Identity(
        val key: String,
        val value: String,
    )

    private fun decodeUtf8(bytes: ByteArray, source: String): String = try {
        StandardCharsets.UTF_8.newDecoder()
            .onMalformedInput(CodingErrorAction.REPORT)
            .onUnmappableCharacter(CodingErrorAction.REPORT)
            .decode(ByteBuffer.wrap(bytes))
            .toString()
    } catch (e: CharacterCodingException) {
        throw InvalidTemplateException("$source is not valid UTF-8", e)
    }

    private fun parseTemplateEntries(text: String): List<Entry> {
        val entries = mutableListOf<Entry>()
        text.lineSequence().forEachIndexed { index, rawLine ->
            val line = rawLine.trim()
            if (line.isEmpty() || line.startsWith('#') || line.startsWith(';')) {
                return@forEachIndexed
            }
            val identity = parseTemplateIdentity(line)
                ?: throw InvalidTemplateException(
                    "Invalid customphrase template line ${index + 1}: $rawLine"
                )
            entries += Entry(rawLine = rawLine, identity = identity)
        }
        return entries
    }

    private fun parseTemplateIdentity(line: String): Identity? {
        val equals = line.indexOf('=')
        if (equals <= 0) return null
        val comma = line.indexOf(',')
        if (comma <= 0 || comma >= equals) return null

        val key = line.substring(0, comma)
        val order = line.substring(comma + 1, equals)
        val value = line.substring(equals + 1)
        if (!key.matches(ASCII_LETTERS) || !order.matches(ORDER)) return null
        if (order.toIntOrNull() == null) return null
        if (value.isBlank()) return null
        return Identity(key, value)
    }

    /** Parse only enough of a user/marker line to establish key + candidate identity. */
    private fun parseIdentity(rawLine: String): Identity? {
        val line = rawLine.trim()
        if (line.isEmpty() || line.startsWith('#') || line.startsWith(';')) return null
        val equals = line.indexOf('=')
        if (equals <= 0) return null
        val comma = line.indexOf(',')
        if (comma <= 0 || comma >= equals) return null
        val key = line.substring(0, comma).trim()
        val value = line.substring(equals + 1)
        if (key.isEmpty() || value.isEmpty()) return null
        return Identity(key, value)
    }

    private fun appendEntries(existing: String, additions: List<Entry>, sectionName: String): String =
        buildString {
            append(existing)
            if (existing.isNotEmpty()) {
                append(if (existing.endsWith('\n')) "\n" else "\n\n")
            }
            if (sectionName.isNotBlank()) {
                append("# ")
                append(sectionName)
                append("（自动合并）\n")
            }
            additions.forEachIndexed { index, entry ->
                if (index > 0) append('\n')
                append(entry.rawLine)
            }
            append('\n')
        }

    private fun buildMarkerContent(templateHash: String, entries: List<Entry>): String =
        buildString {
            append(templateHash)
            append('\n')
            entries.forEach { entry ->
                append(entry.rawLine)
                append('\n')
            }
        }

    private fun markerHash(markerText: String?): String? =
        markerText?.lineSequence()?.firstOrNull()?.trim()?.takeIf { it.isNotEmpty() }

    private fun sha256Hex(bytes: ByteArray): String =
        MessageDigest.getInstance("SHA-256")
            .digest(bytes)
            .joinToString("") { byte ->
                (byte.toInt() and 0xff).toString(16).padStart(2, '0')
            }

    private val ASCII_LETTERS = Regex("[A-Za-z]+")
    private val ORDER = Regex("-?[1-9][0-9]*")
}
