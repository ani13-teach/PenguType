/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.utils

import android.util.Log
import timber.log.Timber
import java.io.BufferedWriter
import java.io.File
import java.io.FileOutputStream
import java.io.OutputStreamWriter
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.Executors

/**
 * A copy of the app's own logs on disk.
 *
 * The real-time log page builds its text by reading `logcat`, and some devices hand an app
 * nothing back, which leaves an export from that page with no log lines in it at all. These lines
 * are written from inside the app instead, so there is always something to look at afterwards.
 */
object LogFile {

    private const val DIR_NAME = "logs"
    private const val FILE_NAME = "app.log"
    private const val ROTATED_NAME = "app.log.1"

    /** Once both files hold this much, the older one is dropped. */
    private const val MAX_BYTES = 2L * 1024 * 1024

    private val lock = Any()

    @Volatile
    private var dir: File? = null

    private var writer: BufferedWriter? = null

    // Off the caller's thread: a keystroke should never wait for the disk.
    private val executor = Executors.newSingleThreadExecutor { runnable ->
        Thread(runnable, "LogFile").apply { isDaemon = true }
    }

    private val timeFormat = SimpleDateFormat("MM-dd HH:mm:ss.SSS", Locale.US)

    /** Pass a directory the app can always write to. Later calls do nothing. */
    fun init(baseDir: File) {
        synchronized(lock) {
            if (dir != null) return
            val d = File(baseDir, DIR_NAME)
            if (d.isDirectory || d.mkdirs()) dir = d
        }
    }

    /** Drops the line if logging is not set up or the disk refuses; logging never throws. */
    fun append(line: String) {
        if (dir == null) return
        runCatching { executor.execute { write(line) } }
    }

    /** Latest [maxLines] recorded lines, oldest first. Empty when nothing was recorded. */
    fun tail(maxLines: Int): List<String> {
        val d = dir ?: return emptyList()
        val lines = runCatching {
            listOf(ROTATED_NAME, FILE_NAME).flatMap { name ->
                File(d, name).takeIf { it.isFile }?.readLines() ?: emptyList()
            }
        }.getOrDefault(emptyList())
        return if (lines.size > maxLines) lines.takeLast(maxLines) else lines
    }

    private fun write(line: String) {
        synchronized(lock) {
            val d = dir ?: return
            runCatching {
                val file = File(d, FILE_NAME)
                val out = writer ?: BufferedWriter(OutputStreamWriter(FileOutputStream(file, true)))
                    .also { writer = it }
                out.write(timeFormat.format(Date()))
                out.write(" ")
                out.write(line)
                out.newLine()
                out.flush()
                if (file.length() > MAX_BYTES) {
                    out.close()
                    writer = null
                    File(d, ROTATED_NAME).delete()
                    file.renameTo(File(d, ROTATED_NAME))
                }
            }.onFailure {
                runCatching { writer?.close() }
                writer = null
            }
        }
    }
}

/** Sends every log call to [LogFile]. */
class LogFileTree : Timber.Tree() {

    override fun log(priority: Int, tag: String?, message: String, t: Throwable?) {
        val level = when (priority) {
            Log.VERBOSE -> "V"
            Log.DEBUG -> "D"
            Log.INFO -> "I"
            Log.WARN -> "W"
            Log.ERROR -> "E"
            else -> "F"
        }
        LogFile.append(
            buildString {
                append("$level [${Thread.currentThread().name}] $message")
                if (t != null) {
                    append('\n')
                    append(t.stackTraceToString().trimEnd())
                }
            }
        )
    }
}
