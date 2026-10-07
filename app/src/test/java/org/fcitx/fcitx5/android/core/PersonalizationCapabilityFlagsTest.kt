/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.core

import android.text.InputType
import android.view.inputmethod.EditorInfo
import org.junit.Assert.*
import org.junit.Test

class PersonalizationCapabilityFlagsTest {
    @Test fun ordinaryEditorsAdvertiseSurroundingTextButTypeNullDoesNot() {
        assertTrue(CapabilityFlags.DefaultFlags.has(CapabilityFlag.SurroundingText))
        assertTrue(CapabilityFlags.fromInputType(InputType.TYPE_CLASS_TEXT)
            .has(CapabilityFlag.SurroundingText))
        val raw = CapabilityFlags.fromInputType(InputType.TYPE_NULL)
        assertFalse(raw.has(CapabilityFlag.SurroundingText))
        assertFalse(raw.has(CapabilityFlag.Preedit))
    }

    @Test fun numericPasswordIsPrivateWithoutChangingNumberFlags() {
        val flags = CapabilityFlags.fromInputType(InputType.TYPE_CLASS_NUMBER or
            InputType.TYPE_NUMBER_VARIATION_PASSWORD or InputType.TYPE_NUMBER_FLAG_DECIMAL)
        assertTrue(flags.has(CapabilityFlag.Password))
        assertTrue(flags.has(CapabilityFlag.Number))
        assertTrue(flags.has(CapabilityFlag.NoSpellCheck))
        assertFalse(CapabilityFlags.fromInputType(InputType.TYPE_CLASS_NUMBER)
            .has(CapabilityFlag.Password))
    }

    @Test fun passwordVariationsRemainPrivate() {
        for (variation in listOf(InputType.TYPE_TEXT_VARIATION_PASSWORD,
            InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD)) {
            assertTrue(CapabilityFlags.fromInputType(InputType.TYPE_CLASS_TEXT or variation)
                .has(CapabilityFlag.Password))
        }
        val visible = CapabilityFlags.fromInputType(InputType.TYPE_CLASS_TEXT or
            InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD)
        assertTrue(visible.has(CapabilityFlag.Sensitive))
        assertTrue(visible.has(CapabilityFlag.NoSpellCheck))
    }

    @Test fun noPersonalizedLearningIsSensitiveForEveryInputClass() {
        for (type in listOf(InputType.TYPE_CLASS_TEXT, InputType.TYPE_CLASS_NUMBER,
            InputType.TYPE_CLASS_PHONE, InputType.TYPE_NULL)) {
            val flags = CapabilityFlags.fromInputType(type,
                EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING or EditorInfo.IME_FLAG_FORCE_ASCII)
            assertTrue(flags.has(CapabilityFlag.Sensitive))
            assertTrue(flags.has(CapabilityFlag.Alpha))
        }
    }

    @Test fun variationBitsAreInterpretedWithinTheirClass() {
        assertFalse(CapabilityFlags.fromInputType(InputType.TYPE_CLASS_TEXT or
            InputType.TYPE_NUMBER_VARIATION_PASSWORD).has(CapabilityFlag.Password))
        assertFalse(CapabilityFlags.fromInputType(InputType.TYPE_CLASS_NUMBER or
            InputType.TYPE_TEXT_VARIATION_PASSWORD).has(CapabilityFlag.Password))
    }
}
