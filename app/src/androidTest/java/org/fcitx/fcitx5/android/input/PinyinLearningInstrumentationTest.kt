/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input

import android.os.SystemClock
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.fcitx.fcitx5.android.core.CapabilityFlag
import org.fcitx.fcitx5.android.core.CapabilityFlags
import org.fcitx.fcitx5.android.core.Fcitx
import org.fcitx.fcitx5.android.core.KeyStates
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test

/** These tests clear learning only in the disposable instrumentation package. */
class PinyinLearningInstrumentationTest {
    private fun withEngine(block: suspend Fcitx.() -> Unit): Unit = runBlocking {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assumeTrue("Requires isolated test package", context.packageName ==
            "org.fcitx.fcitx5.android.imebugtest.debug")
        val engine = Fcitx(context)
        try {
            engine.start()
            withTimeout(30_000) {
                while (!engine.isReady) delay(50)
                engine.setEnabledIme(arrayOf("keyboard-us", "pinyin"))
                engine.activate(23456, context.packageName)
                engine.setCapFlags(CapabilityFlags(CapabilityFlag.Preedit, CapabilityFlag.SurroundingText))
                engine.focus(true)
                engine.activateIme("pinyin")
                val config = engine.getAddonConfig("pinyin")
                config["Prediction"].value = "False"
                config["SpellEnabled"].value = "True"
                engine.setAddonConfig("pinyin", config)
                engine.block()
            }
        } finally {
            engine.stop()
        }
    }

    private suspend fun Fcitx.type(text: String) {
        text.forEach { sendKey(it.toString(), KeyStates.Virtual.states) }
    }

    private suspend fun Fcitx.choose(text: String) {
        val candidates = getCandidates(0, 1024)
        val index = candidates.indexOfFirst { it.text == text }
        assertTrue("Missing candidate $text", index >= 0)
        assertTrue(select(index))
    }

    private suspend fun Fcitx.preferences(): String {
        save()
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        return File(context.getExternalFilesDir(null) ?: context.filesDir,
            "data/pinyin/user.preferences").readText()
    }

    private fun String.hex() = toByteArray(Charsets.UTF_8).joinToString("") {
        (it.toInt() and 255).toString(16).padStart(2, '0')
    }

    private fun rows(wire: String, section: String): List<List<String>> {
        val lines = wire.lineSequence().toList()
        val start = lines.indexOfFirst { it.startsWith("$section ") }
        assertTrue("Missing section $section", start >= 0)
        val count = lines[start].substringAfter(' ').toInt()
        return lines.drop(start + 1).take(count).map { it.split(' ') }
    }

    private fun activeCount(wire: String, input: String, text: String): Int =
        rows(wire, "R").filter { it[0] == input.hex() && it[1] == text.hex() }
            .sumOf { it[5].toInt() + it[11].toInt() }

    private fun learned(wire: String, input: String, text: String): Boolean =
        rows(wire, "A").any {
            it[0] == input.hex() && it[1] == text.hex() && it[6] == "1"
        }

    @Test fun firstCandidateClickLearnsButSpaceIsWeak() = withEngine {
        setAddonSubConfig("pinyin", "clearalldict")
        type("hao")
        val first = getCandidates(0, 1).first().text
        sendKey("space", KeyStates.Virtual.states)
        assertEquals(0, activeCount(preferences(), "hao", first))
        type("hao")
        choose(first)
        assertEquals(1, activeCount(preferences(), "hao", first))
    }

    @Test fun splitAbbreviationImmediatelyLearnsWholePhraseAndUndoRemovesIt() = withEngine {
        setAddonSubConfig("pinyin", "clearalldict")
        type("hd")
        choose("好")
        choose("的")
        assertTrue(learned(preferences(), "hd", "好的"))
        type("hd")
        val index = getCandidates(0, 1024).indexOfFirst { it.text == "好的" }
        assertTrue(index >= 0)
        assertTrue(getCandidateActions(index).any { it.id == 3 })
        triggerCandidateAction(index, 3)
        assertFalse(learned(preferences(), "hd", "好的"))
    }

    @Test fun threeLearnedChineseWordsPrecedePresentAutomaticEnglishByRecency() = withEngine {
        setAddonSubConfig("pinyin", "clearalldict")
        type("yix")
        assertTrue("Missing automatic English yis before learning",
            getCandidates(0, 1024).any { it.text == "yis" })
        reset()
        for (word in listOf("以下", "一些", "一下")) {
            repeat(2) { type("yix"); choose(word) }
        }
        type("yix")
        val candidates = getCandidates(0, 1024).map { it.text }
        assertTrue("Missing automatic English yis after learning", "yis" in candidates)
        assertEquals(listOf("一下", "一些", "以下"), candidates.take(3))
        assertTrue(candidates.indexOf("yis") >= 3)
    }

    @Test fun adjacentCommitsNeedThreeConfirmedOccurrencesEvenAtWindowLimit() = withEngine {
        setAddonSubConfig("pinyin", "clearalldict")
        val epoch = SystemClock.elapsedRealtimeNanos()
        var revision = 0L
        val left = "甲".repeat(128)
        repeat(3) { trial ->
            reset()
            updatePersonalizationContext(epoch, ++revision, left, true)
            type("hao"); choose("好")
            updatePersonalizationContext(epoch, ++revision, left.drop(1) + "好", true)
            type("de"); choose("的")
            assertEquals(trial == 2, learned(preferences(), "haode", "好的"))
        }
    }

    @Test fun unreliableContextBreaksAdjacentLearning() = withEngine {
        setAddonSubConfig("pinyin", "clearalldict")
        val epoch = SystemClock.elapsedRealtimeNanos()
        var revision = 0L
        repeat(3) {
            reset()
            updatePersonalizationContext(epoch, ++revision, "起", true)
            type("hao"); choose("好")
            updatePersonalizationContext(epoch, ++revision, "", false)
            updatePersonalizationContext(epoch, ++revision, "起好", true)
            type("de"); choose("的")
        }
        assertFalse(learned(preferences(), "haode", "好的"))
    }

    @Test fun clearingHalfSelectedInputDoesNotRestoreItsLearning() = withEngine {
        for (operation in listOf("clearuserdict", "clearalldict")) {
            reset()
            setAddonSubConfig("pinyin", "clearalldict")
            type("hd"); choose("好")
            setAddonSubConfig("pinyin", operation)
            val cleared = preferences()
            assertFalse(isEmpty())
            choose("的")
            assertEquals(cleared, preferences())
        }
    }

    @Test fun sensitiveCompositionDoesNotWritePreferences() = withEngine {
        setAddonSubConfig("pinyin", "clearalldict")
        val before = preferences()
        setCapFlags(CapabilityFlags(CapabilityFlag.Preedit, CapabilityFlag.Sensitive))
        type("hao")
        choose("好")
        assertEquals(before, preferences())
    }

    @Test fun phraseLearningSurvivesEngineRestart() {
        withEngine {
            setAddonSubConfig("pinyin", "clearalldict")
            type("hd"); choose("好"); choose("的")
            assertTrue(learned(preferences(), "hd", "好的"))
        }
        withEngine {
            assertTrue(learned(preferences(), "hd", "好的"))
            type("hd")
            assertTrue(getCandidates(0, 1024).any { it.text == "好的" })
        }
    }
}
