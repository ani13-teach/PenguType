/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */

package org.fcitx.fcitx5.android.utils

import org.junit.Assert
import org.junit.Before
import org.junit.Test
import timber.log.Timber
import java.io.File
import java.nio.file.Files

class LogFileTest {

    @Before
    fun setUp() {
        LogFile.init(dir)
    }

    @Test
    fun testLinesReachTheFile() {
        Timber.plant(LogFileTree())
        Timber.e(RuntimeException("boom"), "hello %s", "world")
        awaitWrites()
        val lines = LogFile.tail(Int.MAX_VALUE)
        val line = lines.first { it.contains("hello world") }
        Assert.assertTrue(line, line.contains("E ["))
        Assert.assertTrue("$lines", lines.any { it.contains("java.lang.RuntimeException: boom") })
    }

    @Test
    fun testOldLinesAreDropped() {
        val total = 30_000
        repeat(total) { i -> LogFile.append("marker-$i " + "x".repeat(120)) }
        awaitWrites()
        val lines = LogFile.tail(Int.MAX_VALUE)
        Assert.assertTrue("$lines", lines.last().contains("marker-${total - 1}"))
        Assert.assertTrue("kept ${lines.size} of $total", lines.size < total)
        Assert.assertTrue("kept ${lines.size} of $total", lines.size > 10_000)
    }

    /** Waits until the writer has caught up, which shows up as the files holding still. */
    private fun awaitWrites() {
        val deadline = System.currentTimeMillis() + 120_000
        var lastSize = -1L
        var unchangedSince = System.currentTimeMillis()
        while (System.currentTimeMillis() < deadline) {
            val size = File(dir, "logs").listFiles()?.sumOf { it.length() } ?: 0L
            if (size != lastSize) {
                lastSize = size
                unchangedSince = System.currentTimeMillis()
            } else if (System.currentTimeMillis() - unchangedSince > 1000) {
                return
            }
            Thread.sleep(50)
        }
        Assert.fail("writes never settled: $lastSize bytes")
    }

    companion object {
        private val dir: File = Files.createTempDirectory("LogFileTest").toFile()
    }
}
