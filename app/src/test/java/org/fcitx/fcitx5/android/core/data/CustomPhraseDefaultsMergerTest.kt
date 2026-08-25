/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.fcitx.fcitx5.android.core.data

import java.nio.charset.StandardCharsets
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class CustomPhraseDefaultsMergerTest {

    @Test
    fun firstMergeBuildsOneFileFromBothTemplates() {
        val optical = merge("optical,1=光模块\n# ignored\n")
        val internet = merge(
            "internet,1=网络热词\n",
            existing = optical.mergedCustomPhraseText,
            marker = null,
        )

        assertTrue(optical.shouldWriteCustomPhrase)
        assertTrue(internet.shouldWriteCustomPhrase)
        assertContainsLines(
            internet.mergedCustomPhraseText,
            "optical,1=光模块",
            "internet,1=网络热词",
        )
    }

    @Test
    fun emptyExistingFileReceivesDefaults() {
        val result = merge("default,1=默认\n", existing = "")

        assertTrue(result.shouldWriteCustomPhrase)
        assertContainsLines(result.mergedCustomPhraseText, "default,1=默认")
    }

    @Test
    fun preservesExistingUserEntries() {
        val result = merge(
            "default,1=默认\n",
            existing = "user,1=我的短语\n",
        )

        assertContainsLines(result.mergedCustomPhraseText, "user,1=我的短语", "default,1=默认")
    }

    @Test
    fun sameKeyAndValueSkipsRegardlessOfOrder() {
        val result = merge(
            "same,1=候选\n",
            existing = "same,9=候选\n",
        )

        assertFalse(result.mergedCustomPhraseText.contains("same,1=候选"))
        assertEquals(1, result.mergedCustomPhraseText.count { it == '=' })
    }

    @Test
    fun sameValueWithDifferentKeyIsRetained() {
        val result = merge(
            "fullpinyin,1=永远的神\nshort,1=永远的神\n",
            existing = "fullpinyin,1=永远的神\n",
        )

        assertContainsLines(result.mergedCustomPhraseText, "fullpinyin,1=永远的神", "short,1=永远的神")
    }

    @Test
    fun deletedOldDefaultIsNotRestoredOnTemplateUpgrade() {
        val old = merge("old,1=旧默认\n")
        val userFileAfterDeletion = "user,1=用户短语\n"
        val upgraded = merge(
            "old,1=旧默认\nnew,1=新增默认\n",
            existing = userFileAfterDeletion,
            marker = old.markerContent,
        )

        assertFalse(upgraded.mergedCustomPhraseText.contains("old,1=旧默认"))
        assertContainsLines(upgraded.mergedCustomPhraseText, "user,1=用户短语", "new,1=新增默认")
    }

    @Test
    fun removedTemplateEntryDoesNotDeleteUserFileEntry() {
        val old = merge("kept,1=保留\nremoved,1=下架\n")
        val upgraded = merge(
            "kept,1=保留\n",
            existing = old.mergedCustomPhraseText,
            marker = old.markerContent,
        )

        assertContainsLines(upgraded.mergedCustomPhraseText, "kept,1=保留", "removed,1=下架")
    }

    @Test
    fun userChangedOrderIsNotOverwritten() {
        val old = merge("phrase,1=用户会改顺序\n")
        val upgraded = merge(
            "phrase,1=用户会改顺序\nnew,1=新增\n",
            existing = "phrase,7=用户会改顺序\n",
            marker = old.markerContent,
        )

        assertContainsLines(upgraded.mergedCustomPhraseText, "phrase,7=用户会改顺序", "new,1=新增")
        assertFalse(upgraded.mergedCustomPhraseText.contains("phrase,1=用户会改顺序"))
    }

    @Test
    fun preservesExistingTrailingWhitespaceExactly() {
        val existing = "user,1=保留尾随空白  \n \n"
        val result = merge("default,1=默认\n", existing = existing)

        assertTrue(result.mergedCustomPhraseText.startsWith(existing))
        assertContainsLines(result.mergedCustomPhraseText, "default,1=默认")
    }

    @Test
    fun malformedTemplateFailsAsAWhole() {
        val existing = "user,1=不应改变\n"

        try {
            merge("valid,1=有效\nthis is malformed\n", existing = existing)
            fail("Malformed template should fail without a partial result")
        } catch (_: CustomPhraseDefaultsMerger.InvalidTemplateException) {
            // Expected.
        }
    }

    @Test
    fun invalidUtf8ExistingFileFailsWithoutProducingAMerge() {
        try {
            CustomPhraseDefaultsMerger.merge(
                templateBytes = "default,1=默认\n".toByteArray(StandardCharsets.UTF_8),
                existingCustomPhraseBytes = byteArrayOf(0xc3.toByte(), 0x28),
                previousMarkerBytes = null,
                sectionName = "测试默认短语",
            )
            fail("Invalid UTF-8 user data must not be rewritten")
        } catch (_: CustomPhraseDefaultsMerger.InvalidTemplateException) {
            // Expected.
        }
    }

    @Test
    fun overflowingOrderFailsAsMalformedTemplate() {
        try {
            merge("overflow,999999999999999999999=无效顺序\n")
            fail("Out-of-range order must fail")
        } catch (_: CustomPhraseDefaultsMerger.InvalidTemplateException) {
            // Expected.
        }
    }

    @Test
    fun unchangedHashIsIdempotent() {
        val first = merge("same,1=同一个\n")
        val second = merge(
            "same,1=同一个\n",
            existing = first.mergedCustomPhraseText,
            marker = first.markerContent,
        )

        assertFalse(second.shouldWriteCustomPhrase)
        assertFalse(second.shouldWriteMarker)
        assertEquals(first.mergedCustomPhraseText, second.mergedCustomPhraseText)
    }

    @Test
    fun retryAfterCustomPhraseWriteBeforeMarkerDoesNotDuplicate() {
        val first = merge("retry,1=崩溃重试\n")
        val retry = merge(
            "retry,1=崩溃重试\n",
            existing = first.mergedCustomPhraseText,
            marker = null,
        )

        assertFalse(retry.shouldWriteCustomPhrase)
        assertTrue(retry.shouldWriteMarker)
        assertEquals(first.mergedCustomPhraseText, retry.mergedCustomPhraseText)
        assertEquals(first.markerContent, retry.markerContent)
    }

    private fun merge(
        template: String,
        existing: String? = null,
        marker: String? = null,
    ): CustomPhraseDefaultsMerger.MergeResult =
        CustomPhraseDefaultsMerger.merge(
            templateBytes = template.toByteArray(StandardCharsets.UTF_8),
            existingCustomPhraseBytes = existing?.toByteArray(StandardCharsets.UTF_8),
            previousMarkerBytes = marker?.toByteArray(StandardCharsets.UTF_8),
            sectionName = "测试默认短语",
        )

    private fun assertContainsLines(text: String, vararg expected: String) {
        expected.forEach { line ->
            assertTrue("Missing line: $line\n$text", text.lineSequence().any { it == line })
        }
    }
}
