/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input

import androidx.test.platform.app.InstrumentationRegistry
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.fcitx.fcitx5.android.core.CapabilityFlag
import org.fcitx.fcitx5.android.core.CapabilityFlags
import org.fcitx.fcitx5.android.core.Fcitx
import org.fcitx.fcitx5.android.core.KeyStates
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test

/** Native routing regression. Only runs in a disposable package, never the daily IME. */
class PinyinKeyRoutingInstrumentationTest {
    private fun withEngine(block: suspend Fcitx.() -> Unit): Unit = runBlocking {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assumeTrue("Requires isolated test package", context.packageName ==
            "org.fcitx.fcitx5.android.imebugtest.debug")
        val fcitx = Fcitx(context)
        try {
            fcitx.start()
            withTimeout(15_000) {
                while (!fcitx.isReady) delay(50)
                fcitx.setEnabledIme(arrayOf("keyboard-us", "pinyin"))
                fcitx.activate(12345, context.packageName)
                fcitx.setCapFlags(CapabilityFlags(CapabilityFlag.Preedit))
                fcitx.focus(true)
                fcitx.activateIme("pinyin")
                assertEquals("pinyin", fcitx.currentIme().uniqueName)
                fcitx.block()
            }
        } finally {
            fcitx.stop()
        }
    }

    private suspend fun Fcitx.typeVirtual(text: String) {
        // Match CommonKeyActionListener: string key and the virtual-key flag.
        text.forEach { sendKey(it.toString(), KeyStates.Virtual.states) }
    }

    @Test
    fun focusedVirtualLettersProducePinyinCandidates() = withEngine {
        typeVirtual("nihao")
        assertEquals("你好", getCandidates(0, 1).firstOrNull()?.text)
        assertTrue(select(0))
    }

    @Test
    fun virtualLettersRestoreFocusWithoutChangingSelectedPinyin() = withEngine {
        // The UI still labels this context 拼音 even though it has lost native focus.
        focus(false)
        assertEquals("pinyin", currentIme().uniqueName)
        typeVirtual("nihao")
        assertEquals("你好", getCandidates(0, 1).firstOrNull()?.text)
        assertTrue(select(0))
    }

    @Test
    fun unfocusedPhysicalLettersDoNotRestoreFocus() = withEngine {
        focus(false)
        "nihao".forEach { sendKey(it) }
        assertTrue(getCandidates(0, 1).isEmpty())
    }

    @Test
    fun virtualFocusRecoveryRespectsEnglishMode() = withEngine {
        activateIme("keyboard-us")
        focus(false)
        typeVirtual("nihao")
        assertEquals("keyboard-us", currentIme().uniqueName)
        assertTrue(getCandidates(0, 1).none { it.text == "你好" })
    }

    @Test
    fun virtualFocusRecoveryRespectsPasswordMode() = withEngine {
        focus(false)
        setCapFlags(CapabilityFlags(CapabilityFlag.Password))
        typeVirtual("nihao")
        assertTrue(getCandidates(0, 1).isEmpty())
    }
}
