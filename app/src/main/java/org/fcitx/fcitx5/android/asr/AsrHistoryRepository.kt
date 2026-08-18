/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.Serializable
import kotlinx.serialization.builtins.ListSerializer
import kotlinx.serialization.json.Json
import java.io.File

@Serializable
data class AsrHistoryEntry(
    val id: Long,
    val timestamp: Long,
    val text: String,
    val audioDurationMs: Long,
    val requestDurationMs: Long,
)

/** Stores recognition text only. Raw microphone audio is never retained. */
class AsrHistoryRepository(context: Context) {
    private val file = File(context.filesDir, "mimo_asr_history.json")
    private val json = Json { ignoreUnknownKeys = true; prettyPrint = false }

    suspend fun add(text: String, audioDurationMs: Long, requestDurationMs: Long) = withContext(Dispatchers.IO) {
        synchronized(lock) {
            val entries = readUnsafe().toMutableList()
            entries.add(
                0,
                AsrHistoryEntry(
                    id = System.currentTimeMillis(),
                    timestamp = System.currentTimeMillis(),
                    text = text,
                    audioDurationMs = audioDurationMs,
                    requestDurationMs = requestDurationMs,
                )
            )
            writeUnsafe(entries.take(maxEntries))
        }
    }

    suspend fun list(): List<AsrHistoryEntry> = withContext(Dispatchers.IO) {
        synchronized(lock) { readUnsafe() }
    }

    suspend fun delete(id: Long) = withContext(Dispatchers.IO) {
        synchronized(lock) { writeUnsafe(readUnsafe().filterNot { it.id == id }) }
    }

    suspend fun clear() = withContext(Dispatchers.IO) {
        synchronized(lock) { if (file.exists()) file.delete() }
    }

    private fun readUnsafe(): List<AsrHistoryEntry> {
        if (!file.exists()) return emptyList()
        return runCatching {
            json.decodeFromString(ListSerializer(AsrHistoryEntry.serializer()), file.readText())
        }.getOrDefault(emptyList())
    }

    private fun writeUnsafe(entries: List<AsrHistoryEntry>) {
        val temporary = File(file.parentFile, "${file.name}.tmp")
        temporary.writeText(json.encodeToString(ListSerializer(AsrHistoryEntry.serializer()), entries))
        if (!temporary.renameTo(file)) {
            file.writeText(temporary.readText())
            temporary.delete()
        }
    }

    companion object {
        private val lock = Any()
        private const val maxEntries = 2_000
    }
}
