/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2026 Fcitx5 for Android Contributors
 */
package org.fcitx.fcitx5.android.asr

/** Stable, successfully submitted sentences only. Finish waits for a reentrant editor callback. */
internal class RealtimeTranscript {
    private val text = StringBuilder()
    private var delivering = false
    private var finished = false
    private var finishCallback: ((String) -> Unit)? = null

    fun deliver(sentence: String, commit: () -> Boolean): Boolean {
        if (finished) return false
        check(!delivering)
        delivering = true
        try {
            val accepted = commit()
            if (accepted) text.append(sentence)
            return accepted
        } finally {
            delivering = false
            finishCallback?.let { callback ->
                finishCallback = null
                callback(text.toString())
            }
        }
    }

    fun finish(callback: (String) -> Unit) {
        if (finished) return
        finished = true
        if (delivering) finishCallback = callback else callback(text.toString())
    }
}
