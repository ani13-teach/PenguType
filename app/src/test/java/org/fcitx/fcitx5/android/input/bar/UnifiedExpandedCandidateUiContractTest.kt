package org.fcitx.fcitx5.android.input.bar

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.file.Files
import java.nio.file.Path
import java.nio.charset.StandardCharsets

class UnifiedExpandedCandidateUiContractTest {

    @Test
    fun expandedCandidateWindowHidesHorizontalStripAndUsesFiveColumnGrid() {
        val barSource = readMainSource(
            "org/fcitx/fcitx5/android/input/bar/KawaiiBarComponent.kt"
        )
        val gridSource = readMainSource(
            "org/fcitx/fcitx5/android/input/candidates/expanded/window/GridExpandedCandidateWindow.kt"
        )
        val stateMachineSource = readMainSource(
            "org/fcitx/fcitx5/android/input/bar/KawaiiBarStateMachine.kt"
        )
        val expandedWindowSource = readMainSource(
            "org/fcitx/fcitx5/android/input/candidates/expanded/window/BaseExpandedCandidateWindow.kt"
        )

        assertTrue(
            "Expanded candidate windows must hide the separate horizontal candidate strip",
            Regex(
                """is GridExpandedCandidateWindow, is FlexboxExpandedCandidateWindow ->\s*\{\s*titleUi\.setReturnButtonOnClickListener\s*\{\s*windowManager\.attachWindow\(KeyboardWindow\)\s*}\s*barStateMachine\.push\(ExtendedWindowAttached\)\s*}"""
            ).containsMatchIn(barSource)
        )
        assertFalse(
            "Expanded candidate windows must not leave the horizontal candidate strip visible",
            barSource.contains(
                "is GridExpandedCandidateWindow, is FlexboxExpandedCandidateWindow -> Unit"
            )
        )
        assertTrue(
            "The expand button must always open the unified grid window",
            barSource.contains("windowManager.attachWindow(GridExpandedCandidateWindow())")
        )
        assertTrue(
            "The portrait pinyin candidate page must remain a five-column grid",
            Regex("""if \(enabled && context\.resources\.configuration\.orientation == Configuration\.ORIENTATION_PORTRAIT\)\s*5""")
                .containsMatchIn(gridSource)
        )
        assertTrue(
            "Attaching an expanded window must replace the candidate bar with the title bar",
            stateMachineSource.contains("from(Candidate) transitTo Title")
        )
        assertTrue(
            "Detaching the expanded window must restore the candidate bar when candidates remain",
            stateMachineSource.contains("from(Title) transitTo Candidate on (CandidateEmpty to false)")
        )
        assertTrue(
            "The unified grid must start at candidate zero because the horizontal strip is hidden",
            expandedWindowSource.contains("adapter.refreshWithOffset(0)")
        )
        assertFalse(
            "The hidden horizontal strip offset must not swallow the first candidates",
            expandedWindowSource.contains("adapter.refreshWithOffset(it)")
        )
    }

    private fun readMainSource(relative: String): String {
        val start = Path.of(System.getProperty("user.dir") ?: ".").toAbsolutePath().normalize()
        val candidates = generateSequence(start) { it.parent }
            .flatMap { directory ->
                sequenceOf(
                    directory.resolve("app/src/main/java/$relative"),
                    directory.resolve("src/main/java/$relative"),
                )
            }
        val source = candidates.firstOrNull { Files.isRegularFile(it) }
            ?: error("Unable to locate main source: $relative")
        return String(Files.readAllBytes(source), StandardCharsets.UTF_8)
    }
}
