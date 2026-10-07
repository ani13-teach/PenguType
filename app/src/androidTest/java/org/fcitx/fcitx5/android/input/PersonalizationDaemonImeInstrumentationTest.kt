/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.fcitx.fcitx5.android.input

import android.app.Activity
import android.app.ActivityManager
import android.content.ComponentName
import android.content.Intent
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import android.view.WindowInsets
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.runner.lifecycle.ActivityLifecycleCallback
import androidx.test.runner.lifecycle.ActivityLifecycleMonitorRegistry
import androidx.test.runner.lifecycle.Stage
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.fcitx.fcitx5.android.core.Fcitx
import org.fcitx.fcitx5.android.core.FcitxAPI
import org.fcitx.fcitx5.android.daemon.FcitxDaemon
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.lang.reflect.Modifier
import java.util.UUID
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference

/** Run only against the already-selected isolated IME; never changes IME settings or user data. */
class PersonalizationDaemonImeInstrumentationTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()

    private companion object {
        const val ISOLATED_PACKAGE = "org.fcitx.fcitx5.android.personalizationtest.debug"
        const val HOST_CLASS = "org.fcitx.fcitx5.android.input.PersonalizationImeEditorHostActivity"
        const val SERVICE_CLASS = "org.fcitx.fcitx5.android.input.FcitxInputMethodService"
        const val TIMEOUT_MS = 15_000L
    }

    private fun selectedIme(): ComponentName? = Settings.Secure.getString(
        instrumentation.targetContext.contentResolver, Settings.Secure.DEFAULT_INPUT_METHOD
    )?.let(ComponentName::unflattenFromString)

    private fun assumeIsolatedSelectedIme() {
        assumeTrue(
            "SKIP: target must be exactly $ISOLATED_PACKAGE (daily/debug/release are excluded)",
            instrumentation.targetContext.packageName == ISOLATED_PACKAGE
        )
        assumeTrue(
            "SKIP: the isolated Fcitx service must already be the default IME; test does not switch it",
            selectedIme() == ComponentName(ISOLATED_PACKAGE, SERVICE_CLASS)
        )
    }

    private fun <T : Any> onMain(block: () -> T): T {
        val result = AtomicReference<T>()
        instrumentation.runOnMainSync { result.set(block()) }
        return result.get()
    }

    private suspend fun awaitUi(message: String, predicate: () -> Boolean) {
        val deadline = SystemClock.elapsedRealtime() + TIMEOUT_MS
        while (true) {
            if (onMain(predicate)) return
            assertTrue(message, SystemClock.elapsedRealtime() < deadline)
            delay(50)
        }
    }

    @Test
    fun daemonWrapperImplementsAndForwardsPersonalizationContext(): Unit = runBlocking {
        assumeIsolatedSelectedIme()
        val client = "${javaClass.name}.wrapper.${UUID.randomUUID()}"
        val connection = FcitxDaemon.connect(client)
        try {
            withTimeout(TIMEOUT_MS) {
                connection.runOnReady {
                    assertFalse("Regression must call the daemon wrapper, not direct Fcitx", this is Fcitx)
                    FcitxAPI::class.java.methods.filter { Modifier.isAbstract(it.modifiers) }
                        .forEach { method ->
                            val implementation = javaClass.getMethod(method.name, *method.parameterTypes)
                            assertFalse(
                                "Daemon wrapper lacks concrete implementation: $method",
                                Modifier.isAbstract(implementation.modifiers)
                            )
                        }
                    // Negative coordinates are rejected by native: exercise the complete call
                    // without advancing the service's epoch/revision or replacing its context.
                    updatePersonalizationContext(-1L, -1L, "daemon-wrapper-fixture", true)
                    updatePersonalizationContext(-1L, -1L, "", false)
                }
            }
        } finally {
            FcitxDaemon.disconnect(client)
        }
    }

    @Test
    fun selectedSystemImeCommitsThroughDaemonIntoRealEditor(): Unit = runBlocking {
        assumeIsolatedSelectedIme()
        assumeTrue("SKIP: WindowInsets.Type.ime visibility requires Android 11+",
            Build.VERSION.SDK_INT >= Build.VERSION_CODES.R)
        val host = AtomicReference<Activity>()
        val resumed = CountDownLatch(1)
        val closing = AtomicBoolean(false)
        val launchFailure = AtomicReference<Throwable>()
        val client = "${javaClass.name}.systemIme.${UUID.randomUUID()}"
        val launchTokenKey = "${javaClass.name}.hostLaunchToken"
        val lifecycle = ActivityLifecycleMonitorRegistry.getInstance()
        var callbackRegistered = false
        var launchIssued = false
        val callback = ActivityLifecycleCallback { activity, stage ->
            if (activity.javaClass.name == HOST_CLASS &&
                activity.intent.getStringExtra(launchTokenKey) == client
            ) {
                // CREATED also captures a host whose launch times out before RESUMED.
                if (stage == Stage.CREATED) host.compareAndSet(null, activity)
                if (host.get() === activity) {
                    if (closing.get() && (stage == Stage.CREATED || stage == Stage.RESUMED)) {
                        activity.finishAndRemoveTask()
                    } else if (!closing.get() && stage == Stage.RESUMED) {
                        resumed.countDown()
                    }
                }
            }
        }
        var connected = false
        try {
            assertTrue("Main thread must accept the asynchronous host launch",
                Handler(Looper.getMainLooper()).post {
                    // A timed-out launch still queued on a blocked main thread must not run.
                    if (!closing.get()) {
                        try {
                            lifecycle.addLifecycleCallback(callback)
                            callbackRegistered = true
                            launchIssued = true
                            instrumentation.targetContext.startActivity(
                                Intent().setComponent(ComponentName(ISOLATED_PACKAGE, HOST_CLASS))
                                    .putExtra(launchTokenKey, client)
                                    // Give this launch its own task so pending-launch cleanup
                                    // cannot remove another activity's task.
                                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_MULTIPLE_TASK)
                            )
                        } catch (failure: Throwable) {
                            launchFailure.set(failure)
                            resumed.countDown()
                        }
                    }
                })
            val reachedResume = resumed.await(TIMEOUT_MS, TimeUnit.MILLISECONDS)
            launchFailure.get()?.let { throw it }
            assertTrue("Debug editor host must reach RESUMED within ${TIMEOUT_MS}ms", reachedResume)
            val activity = requireNotNull(host.get())
            val editor = onMain { requireNotNull(activity.findViewById<EditText>(android.R.id.edit)) }
            val imm = activity.getSystemService(InputMethodManager::class.java)
            awaitUi("Debug editor must own window focus before requesting the system IME") {
                editor.isAttachedToWindow && editor.hasWindowFocus() && editor.hasFocus()
            }
            onMain { imm.showSoftInput(editor, InputMethodManager.SHOW_IMPLICIT) }
            awaitUi("Selected IME must become active and visible; opening the app alone is insufficient") {
                imm.isActive(editor) &&
                    editor.rootWindowInsets?.isVisible(WindowInsets.Type.ime()) == true
            }
            assertEquals("Default IME must remain the isolated service",
                ComponentName(ISOLATED_PACKAGE, SERVICE_CLASS), selectedIme())
            val connection = FcitxDaemon.connect(client)
            connected = true
            withTimeout(TIMEOUT_MS) {
                connection.runOnReady {
                    assertFalse("Keys must pass through the same daemon wrapper as the service", this is Fcitx)
                    assertEquals("Choose pinyin in the isolated IME before running; test does not change settings",
                        "pinyin", currentIme().uniqueName)
                    // System onStartInput/onStartInputView establish focus, capabilities and
                    // personalization context. Do not replace that initialization from the test.
                    "nihao".forEach {
                        sendKey(it)
                        delay(50)
                    }
                    awaitUi("The real service must deliver composing text before candidate selection") {
                        val text = editor.text
                        BaseInputConnection.getComposingSpanStart(text) >= 0 && text.isNotEmpty()
                    }
                    assertEquals("Pinyin first candidate must be 你好", "你好",
                        getCandidates(0, 1).firstOrNull()?.text)
                    assertTrue("Native candidate selection must succeed", select(0))
                }
            }
            awaitUi("Real IME commitText must deliver finalized 你好 to the host's real InputConnection") {
                editor.text.toString() == "你好" &&
                    BaseInputConnection.getComposingSpanStart(editor.text) == -1 &&
                    BaseInputConnection.getComposingSpanEnd(editor.text) == -1
            }
            onMain {
                assertTrue("IME must still serve this editor after committing", imm.isActive(editor))
                assertTrue("Keyboard must remain visible after committing",
                    editor.rootWindowInsets?.isVisible(WindowInsets.Type.ime()) == true)
                assertEquals("你好", editor.text.toString())
                assertEquals(-1, BaseInputConnection.getComposingSpanStart(editor.text))
                assertEquals(-1, BaseInputConnection.getComposingSpanEnd(editor.text))
            }
            assertEquals("Test must not switch the default IME",
                ComponentName(ISOLATED_PACKAGE, SERVICE_CLASS), selectedIme())
        } finally {
            // Cancel queued launches before main-thread cleanup; callbacks that arrive
            // in between capture and finish only the host bearing our unique token.
            closing.set(true)
            try {
                onMain {
                    try {
                        val activity = host.get()
                        if (activity != null) {
                            try {
                                activity.getSystemService(InputMethodManager::class.java)
                                    .hideSoftInputFromWindow(activity.window.decorView.windowToken, 0)
                            } finally {
                                activity.finishAndRemoveTask()
                            }
                        } else if (launchIssued) {
                            // startActivity may have created a task before CREATED is
                            // delivered. Remove that pending task before detaching the callback.
                            instrumentation.targetContext.getSystemService(ActivityManager::class.java)
                                .appTasks.filter { task ->
                                    val intent = task.taskInfo.baseIntent
                                    intent.component == ComponentName(ISOLATED_PACKAGE, HOST_CLASS) &&
                                        intent.getStringExtra(launchTokenKey) == client
                                }.forEach { it.finishAndRemoveTask() }
                        }
                    } finally {
                        if (callbackRegistered) lifecycle.removeLifecycleCallback(callback)
                    }
                }
            } finally {
                if (connected) FcitxDaemon.disconnect(client)
            }
        }
    }
}
