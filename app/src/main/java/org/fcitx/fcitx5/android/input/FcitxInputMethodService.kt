/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2021-2026 Fcitx5 for Android Contributors
 */

package org.fcitx.fcitx5.android.input

import android.annotation.SuppressLint
import android.app.Dialog
import android.content.pm.ActivityInfo
import android.content.res.ColorStateList
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.drawable.Icon
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.text.InputType
import android.text.Spanned
import android.util.LruCache
import android.util.Size
import android.view.KeyCharacterMap
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.WindowManager
import android.view.inputmethod.CursorAnchorInfo
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InlineSuggestionsRequest
import android.view.inputmethod.InlineSuggestionsResponse
import android.view.inputmethod.InputMethodSubtype
import android.widget.FrameLayout
import android.widget.Toast
import android.widget.inline.InlinePresentationSpec
import androidx.annotation.Keep
import androidx.annotation.RequiresApi
import androidx.autofill.inline.UiVersions
import androidx.autofill.inline.common.ImageViewStyle
import androidx.autofill.inline.common.TextViewStyle
import androidx.autofill.inline.common.ViewStyle
import androidx.autofill.inline.v1.InlineSuggestionUi
import androidx.core.view.updateLayoutParams
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.channels.consumeEach
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.fcitx.fcitx5.android.R
import org.fcitx.fcitx5.android.asr.AsrHistoryRepository
import org.fcitx.fcitx5.android.asr.AsrSettings
import org.fcitx.fcitx5.android.asr.AsrSessionController

import org.fcitx.fcitx5.android.core.CapabilityFlag
import org.fcitx.fcitx5.android.core.CapabilityFlags
import org.fcitx.fcitx5.android.core.FcitxAPI
import org.fcitx.fcitx5.android.core.FcitxEvent
import org.fcitx.fcitx5.android.core.FcitxKeyMapping
import org.fcitx.fcitx5.android.core.FormattedText
import org.fcitx.fcitx5.android.core.KeyStates
import org.fcitx.fcitx5.android.core.KeySym
import org.fcitx.fcitx5.android.core.ScancodeMapping
import org.fcitx.fcitx5.android.core.SubtypeManager
import org.fcitx.fcitx5.android.core.TextFormatFlag
import org.fcitx.fcitx5.android.daemon.FcitxConnection
import org.fcitx.fcitx5.android.daemon.FcitxDaemon
import org.fcitx.fcitx5.android.data.InputFeedbacks
import org.fcitx.fcitx5.android.data.prefs.AppPrefs
import org.fcitx.fcitx5.android.data.prefs.ManagedPreference
import org.fcitx.fcitx5.android.data.prefs.ManagedPreferenceProvider
import org.fcitx.fcitx5.android.data.theme.Theme
import org.fcitx.fcitx5.android.data.theme.ThemeManager
import org.fcitx.fcitx5.android.input.cursor.CursorRange
import org.fcitx.fcitx5.android.input.cursor.CursorTracker
import org.fcitx.fcitx5.android.utils.AppUtil
import org.fcitx.fcitx5.android.utils.InputMethodUtil
import org.fcitx.fcitx5.android.utils.alpha
import org.fcitx.fcitx5.android.utils.forceShowSelf
import org.fcitx.fcitx5.android.utils.inputMethodManager
import org.fcitx.fcitx5.android.utils.isTypeNull
import org.fcitx.fcitx5.android.utils.monitorCursorAnchor
import org.fcitx.fcitx5.android.utils.styledFloat
import org.fcitx.fcitx5.android.utils.withBatchEdit
import splitties.bitflags.hasFlag
import splitties.dimensions.dp
import splitties.resources.styledColor
import timber.log.Timber
import kotlin.math.max

class FcitxInputMethodService : LifecycleInputMethodService() {

    private lateinit var fcitx: FcitxConnection

    private var jobs = Channel<Job>(capacity = Channel.UNLIMITED)

    private val cachedKeyEvents = LruCache<Int, KeyEvent>(78)
    private var cachedKeyEventIndex = 0

    /**
     * Saves MetaState produced by hardware keyboard with "sticky" modifier keys, to clear them in order.
     * See also [InputConnection#clearMetaKeyStates(int)](https://developer.android.com/reference/android/view/inputmethod/InputConnection#clearMetaKeyStates(int))
     */
    private var lastMetaState: Int = 0

    private lateinit var pkgNameCache: PackageNameCache

    private lateinit var decorView: View
    private lateinit var contentView: FrameLayout
    private var inputView: InputView? = null
    private var candidatesView: CandidatesView? = null

    private val navbarMgr = NavigationBarManager()
    private val inputDeviceMgr = InputDeviceManager { isVirtualKeyboard ->
        postFcitxJob {
            setCandidatePagingMode(if (isVirtualKeyboard) 0 else 1)
        }
        currentInputConnection?.monitorCursorAnchor(!isVirtualKeyboard)
        if (isVirtualKeyboard) {
            hideStatusIcon()
        } else {
            showStatusIcon(StatusIconMapping.fromEntry(fcitx.runImmediately { inputMethodEntryCached }))
        }
        window.window?.let {
            navbarMgr.evaluate(it, isVirtualKeyboard)
        }
    }

    private var capabilityFlags = CapabilityFlags.DefaultFlags

    private val selection = CursorTracker()

    val currentInputSelection: CursorRange
        get() = selection.latest

    private val composing = CursorRange()
    private var composingText = FormattedText.Empty

    private fun resetComposingState() {
        composing.clear()
        composingText = FormattedText.Empty
    }

    private var cursorUpdateIndex: Int = 0

    private var highlightColor: Int = 0x66008577 // material_deep_teal_500 with alpha 0.4

    private val prefs = AppPrefs.getInstance()
    private val inlineSuggestions by prefs.keyboard.inlineSuggestions
    private val ignoreSystemCursor by prefs.advanced.ignoreSystemCursor

    // Monotonic across service recreation while the native daemon remains alive.
    private var editorEpoch = SystemClock.elapsedRealtimeNanos()
    private var personalizationRevision = 0L
    private var personalizationEditor: InputConnection? = null
    private var personalizationReady = false
    private var personalizationBarrierRevision = -1L
    private var asrEditor: InputConnection? = null
    private var asrEditorEpoch = -1L
    private var speechDraft: SpeechDraftSession? = null
    private var speechFcitxIsolated = false
    private var streamHistoryRecorded = false

    private val asrHistory by lazy { AsrHistoryRepository(this) }
    private val asrController by lazy {
        AsrSessionController(
            context = this,
            scope = lifecycleScope,
            onStateChanged = { state -> inputView?.onAsrStateChanged(state) },
            onResult = { text, audioDurationMs, requestDurationMs ->
                if (asrEditorEpoch == editorEpoch && asrEditor === currentInputConnection) {
                    commitText(text)
                    lifecycleScope.launch {
                        asrHistory.add(text, audioDurationMs, requestDurationMs)
                    }
                }
                asrEditor = null
                refreshPersonalizationContext()
            },
            onError = { message ->
                asrEditor = null
                refreshPersonalizationContext()
                Toast.makeText(this, message, Toast.LENGTH_LONG).show()
            },
            onStreamReady = ::beginSpeechDraft,
            onPartial = ::updateSpeechDraft,
            onSentence = ::commitSpeechSentence,
            onStreamFinished = { text, audioDurationMs, requestDurationMs ->
                releaseSpeechDraft()
                asrEditor = null
                refreshPersonalizationContext()
                if (text.isNotBlank() && !streamHistoryRecorded) {
                    streamHistoryRecorded = true
                    lifecycleScope.launch {
                        asrHistory.add(text, audioDurationMs, requestDurationMs)
                    }
                }
            }
        )
    }

    fun startAsr() {
        // A second start must not overwrite the active stream's binding, even if settings changed.
        if (asrController.state.isActive) return
        val realtime = AsrSettings.provider(this) == AsrSettings.Provider.TencentRealtime
        val ic = currentInputConnection
        if (ic == null || selection.latest.start < 0 || selection.latest.end < 0 ||
            currentInputEditorInfo?.isTypeNull() != false
        ) {
            Toast.makeText(this, R.string.asr_no_editor, Toast.LENGTH_LONG).show()
            return
        }
        asrEditor = ic
        asrEditorEpoch = editorEpoch
        streamHistoryRecorded = false
        val pending = if (realtime) SpeechDraftSession(
            editorEpoch, ic, selection.latest.start, selection.latest.end
        ) else null
        speechDraft = pending
        // Both HTTP recognition and connecting streams isolate pinyin context.
        refreshPersonalizationContext()
        val result = asrController.start()
        if (result != AsrSessionController.StartResult.Started && speechDraft === pending) {
            speechDraft = null
            asrEditor = null
            refreshPersonalizationContext()
        }
        when (result) {
            AsrSessionController.StartResult.Started -> Unit
            AsrSessionController.StartResult.Disabled -> {
                Toast.makeText(this, R.string.asr_disabled, Toast.LENGTH_LONG).show()
            }
            AsrSessionController.StartResult.ApiKeyMissing -> {
                Toast.makeText(
                    this,
                    if (realtime) R.string.asr_realtime_credentials_required else R.string.asr_api_key_required,
                    Toast.LENGTH_LONG
                ).show()
                openAsrSettings()
            }
            AsrSessionController.StartResult.PermissionMissing -> {
                Toast.makeText(this, R.string.asr_microphone_permission_required, Toast.LENGTH_LONG).show()
                openAsrSettings()
            }
            AsrSessionController.StartResult.Busy -> Unit
            AsrSessionController.StartResult.Failed -> Unit
        }
    }

    fun finishAsr() = asrController.finish()

    fun cancelAsr() {
        speechDraft?.stopAccepting()
        releaseSpeechDraft()
        asrEditor = null
        asrController.cancel()
        refreshPersonalizationContext()
    }

    private fun beginSpeechDraft(): Boolean {
        val draft = speechDraft ?: return false
        if (!draft.begin(editorEpoch, currentInputConnection)) return false
        val ic = asrEditor ?: return false
        // Preserve existing pinyin as text; subsequent Fcitx commits/preedit belong to the old engine.
        if (!ic.finishComposingText()) {
            if (composing.isNotEmpty()) {
                draft.release()
                cancelAsr()
                return false
            }
            draft.usePreviewOnly()
        }
        speechFcitxIsolated = true
        resetComposingState()
        // Without styled reads we cannot prove draft ownership at cleanup time; use the bar preview.
        val extracted = ic.getExtractedText(ExtractedTextRequest().apply {
            flags = InputConnection.GET_TEXT_WITH_STYLES
        }, 0)
        if (extracted?.text !is Spanned &&
            ic.getTextBeforeCursor(0, InputConnection.GET_TEXT_WITH_STYLES) !is Spanned
        ) draft.usePreviewOnly()
        draft.predict(SpeechDraftSession.Cursor(selection.latest.start, selection.latest.end, -1, -1))
        postFcitxJob { focusOutIn() }
        return true
    }

    private fun speechComposingSpan(text: Spanned): Pair<Int, Int> {
        // Extracted styled text need not implement Spannable. Inspect public composing flags
        // instead of BaseInputConnection's private marker, which some editors do not preserve.
        val spans = text.getSpans(0, text.length, Any::class.java).filter {
            text.getSpanFlags(it) and Spanned.SPAN_COMPOSING != 0
        }
        return if (spans.isEmpty()) -1 to -1 else
            spans.minOf { text.getSpanStart(it) } to spans.maxOf { text.getSpanEnd(it) }
    }

    /** Require both the original span and its exact text before replacing/removing our draft. */
    private fun ownsSpeechSpan(draft: SpeechDraftSession, ic: InputConnection): Boolean {
        if (draft.editorEpoch != editorEpoch || draft.editor !== currentInputConnection ||
            composing.isEmpty() || composingText.toString() != draft.draft
        ) return false
        val extracted = ic.getExtractedText(ExtractedTextRequest().apply {
            flags = InputConnection.GET_TEXT_WITH_STYLES
        }, 0)
        val text = extracted?.text as? Spanned
        if (text != null) {
            val (start, end) = speechComposingSpan(text)
            val offset = extracted?.startOffset ?: return false
            return start >= 0 && end > start && draft.ownsSpan(
                editorEpoch, currentInputConnection, composing.start,
                offset + start, offset + end,
                text.subSequence(start, end).toString()
            )
        }
        // Editors may omit extracted text but still expose styled text immediately before cursor.
        if (selection.latest.start != composing.end || selection.latest.isNotEmpty()) return false
        val before = ic.getTextBeforeCursor(draft.draft.length, InputConnection.GET_TEXT_WITH_STYLES)
            as? Spanned ?: return false
        val (start, end) = speechComposingSpan(before)
        return start == 0 && end == before.length && draft.ownsSpan(
            editorEpoch, currentInputConnection, composing.start,
            composing.end - before.length + start, composing.end - before.length + end,
            before.toString()
        )
    }

    private fun speechSelectionUnchanged(ic: InputConnection): Boolean {
        val extracted = ic.getExtractedText(ExtractedTextRequest(), 0) ?: return true
        if (extracted.selectionStart < 0 || extracted.selectionEnd < 0) return true
        val start = extracted.startOffset + extracted.selectionStart
        val end = extracted.startOffset + extracted.selectionEnd
        if (selection.latest.rangeEquals(start, end)) return true
        // Catch an application edit even if its onUpdateSelection callback is still queued.
        selection.resetTo(start, end)
        releaseSpeechDraft(preserveSelection = true)
        cancelAsr()
        return false
    }

    private fun predictSpeechCursor(draft: SpeechDraftSession, start: Int, end: Int = start,
                                    composingStart: Int = -1, composingEnd: Int = -1) {
        selection.predict(start, end)
        draft.predict(SpeechDraftSession.Cursor(start, end, composingStart, composingEnd))
    }

    private fun updateSpeechDraft(text: String) {
        val draft = speechDraft ?: return
        if (!draft.isBound(editorEpoch, currentInputConnection)) return
        val ic = asrEditor ?: return
        if (!speechSelectionUnchanged(ic)) return
        if (draft.ownsDraft && !ownsSpeechSpan(draft, ic)) {
            abandonSpeechDraft()
            return
        }
        val last = selection.latest
        draft.partial(text) { partial ->
            val start = if (draft.ownsDraft) composing.start else last.start
            val formatted = if (partial.isEmpty()) FormattedText.Empty else FormattedText(
                arrayOf(partial), intArrayOf(TextFormatFlag.Underline.flag), partial.length
            )
            ic.beginBatchEdit()
            try {
                predictSpeechCursor(draft, start + partial.length,
                    composingStart = if (partial.isEmpty()) -1 else start,
                    composingEnd = if (partial.isEmpty()) -1 else start + partial.length)
                if (!ic.setComposingText(formatted.toSpannedString(highlightColor), 1)) {
                    // Don't restore a rejected composing region or guess which text an InputFilter kept.
                    draft.rejectPrediction()
                    selection.resetTo(last.start, last.end)
                    if (draft.ownsDraft) cancelAsr()
                    resetComposingState()
                    false
                } else {
                    if (partial.isEmpty()) resetComposingState()
                    else {
                        composing.update(start, start + partial.length)
                        composingText = formatted
                    }
                    true
                }
            } finally {
                ic.endBatchEdit()
            }
        }
    }

    private fun commitSpeechSentence(text: String): Boolean {
        val draft = speechDraft ?: return false
        if (!draft.isBound(editorEpoch, currentInputConnection)) return false
        val ic = asrEditor ?: return false
        if (!speechSelectionUnchanged(ic)) return false
        if (draft.ownsDraft && !ownsSpeechSpan(draft, ic)) {
            abandonSpeechDraft()
            return false
        }
        val success = draft.sentence(text, commit = { sentence ->
            val last = selection.latest
            val start = if (draft.ownsDraft) composing.start else last.start
            ic.beginBatchEdit()
            try {
                predictSpeechCursor(draft, start + sentence.length)
                // Always use commitText here, including when partial equals final, and check success.
                if (ic.commitText(sentence, 1)) {
                    resetComposingState()
                    true
                } else {
                    draft.rejectPrediction()
                    selection.resetTo(last.start, last.end)
                    false
                }
            } finally {
                ic.endBatchEdit()
            }
        }, clear = { clearSpeechDraft(draft) })
        if (!success && draft.ready) cancelAsr()
        return success
    }

    private fun clearSpeechDraft(draft: SpeechDraftSession, preserveSelection: Boolean = false): Boolean {
        if (!draft.ownsDraft) return true
        val ic = asrEditor ?: return false
        if (!ownsSpeechSpan(draft, ic)) return false
        val start = composing.start
        val end = composing.end
        val last = selection.latest
        val savedStart = last.start
        val savedEnd = last.end
        predictSpeechCursor(draft, start)
        if (!ic.setComposingText("", 1)) {
            draft.rejectPrediction()
            selection.resetTo(savedStart, savedEnd)
            return false
        }
        resetComposingState()
        if (!ic.finishComposingText()) return false
        if (preserveSelection) {
            fun afterRemoval(position: Int) = when {
                position <= start -> position
                position >= end -> position - (end - start)
                else -> start
            }
            val targetStart = afterRemoval(savedStart)
            val targetEnd = afterRemoval(savedEnd)
            predictSpeechCursor(draft, targetStart, targetEnd)
            if (!ic.setSelection(targetStart, targetEnd)) {
                draft.rejectPrediction()
                selection.resetTo(start)
                return false
            }
        }
        return true
    }

    private fun abandonSpeechDraft() {
        // The editor altered the span/text. Never manufacture a span over someone else's content.
        resetComposingState()
        speechDraft?.release()
        cancelAsr()
    }

    private fun releaseSpeechDraft(preserveSelection: Boolean = false) {
        val draft = speechDraft ?: return
        val wasReady = draft.ready
        draft.stopAccepting()
        clearSpeechDraft(draft, preserveSelection)
        draft.release()
        speechDraft = null
        if (wasReady) resetComposingState()
        if (speechFcitxIsolated) {
            lifecycleScope.launch {
                postFcitxJob { focusOutIn() }.join()
                if (speechDraft?.ready != true) speechFcitxIsolated = false
            }
        }
    }

    fun openAsrSettings() {
        AppUtil.launchMainToAsr(this)
    }

    private val recreateInputViewPrefs: Array<ManagedPreference<*>> = arrayOf(
        prefs.keyboard.expandKeypressArea,
        prefs.advanced.disableAnimation,
        prefs.advanced.ignoreSystemWindowInsets,
    )

    private fun replaceInputView(theme: Theme): InputView {
        val newInputView = InputView(this, fcitx, theme)
        setInputView(newInputView)
        inputDeviceMgr.setInputView(newInputView)
        inputView = newInputView
        newInputView.onAsrStateChanged(asrController.state)
        return newInputView
    }

    private fun replaceCandidateView(theme: Theme): CandidatesView {
        val newCandidatesView = CandidatesView(this, fcitx, theme)
        // replace CandidatesView manually
        contentView.removeView(candidatesView)
        // put CandidatesView directly under content view
        contentView.addView(newCandidatesView)
        inputDeviceMgr.setCandidatesView(newCandidatesView)
        candidatesView = newCandidatesView
        return newCandidatesView
    }

    private fun replaceInputViews(theme: Theme) {
        navbarMgr.evaluate(window.window!!, inputDeviceMgr.isVirtualKeyboard)
        replaceInputView(theme)
        replaceCandidateView(theme)
    }

    @Keep
    private val recreateInputViewListener = ManagedPreference.OnChangeListener<Any> { _, _ ->
        replaceInputView(ThemeManager.activeTheme)
    }

    @Keep
    private val recreateCandidatesViewListener = ManagedPreferenceProvider.OnChangeListener {
        replaceCandidateView(ThemeManager.activeTheme)
    }

    @Keep
    private val onThemeChangeListener = ThemeManager.OnThemeChangeListener {
        replaceInputViews(it)
    }

    /**
     * Post a fcitx operation to [jobs] to be executed
     *
     * Unlike `fcitx.runOnReady` or `fcitx.launchOnReady` where
     * subsequent operations can start if the prior operation is not finished (suspended),
     * [postFcitxJob] ensures that operations are executed sequentially.
     */
    fun postFcitxJob(block: suspend FcitxAPI.() -> Unit): Job {
        val snapshot = capturePersonalizationContext()
        return enqueueFcitxJob {
            sendPersonalizationContext(snapshot)
            block()
        }
    }

    private fun enqueueFcitxJob(block: suspend FcitxAPI.() -> Unit): Job {
        val job = fcitx.lifecycleScope.launch(start = CoroutineStart.LAZY) {
            fcitx.runOnReady(block)
        }
        jobs.trySend(job)
        return job
    }

    private suspend fun FcitxAPI.sendPersonalizationContext(snapshot: PersonalizationContextSnapshot) {
        // A queued read is never allowed to revive a field which has already ended locally.
        val valid = withContext(Dispatchers.Main.immediate) {
            snapshot.reliable && snapshot.editorEpoch == editorEpoch &&
                personalizationReady && personalizationEditor === currentInputConnection &&
                !capabilityFlags.has(CapabilityFlag.Password) &&
                !capabilityFlags.has(CapabilityFlag.Sensitive) &&
                asrEditor == null && speechDraft == null && !speechFcitxIsolated
        }
        updatePersonalizationContext(snapshot.editorEpoch, snapshot.revision,
            if (valid) snapshot.leftText else "", valid)
    }

    private fun refreshPersonalizationContext(): Job {
        val snapshot = capturePersonalizationContext()
        return enqueueFcitxJob { sendPersonalizationContext(snapshot) }
    }

    private fun capturePersonalizationContext(
        selectionStart: Int = selection.latest.start,
        selectionEnd: Int = selection.latest.end
    ): PersonalizationContextSnapshot {
        val epoch = editorEpoch
        val revision = ++personalizationRevision
        val ic = currentInputConnection
        val allowed = personalizationReady && ic != null && ic === personalizationEditor &&
            !capabilityFlags.has(CapabilityFlag.Password) &&
            !capabilityFlags.has(CapabilityFlag.Sensitive) &&
            capabilityFlags.has(CapabilityFlag.SurroundingText) &&
            asrEditor == null && speechDraft == null && !speechFcitxIsolated
        return PersonalizationContextSnapshot.capture(epoch, revision, selectionStart, selectionEnd,
            if (composing.isEmpty()) -1 else composing.start,
            if (composing.isEmpty()) -1 else composing.end, composingText.toString(), allowed) { request ->
            // Older/uncooperative editors cannot prove the absolute coordinate of a bounded read.
            // Fail closed instead of using extracted text, which may return the entire document.
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S || ic == null) return@capture null
            val surrounding = ic.getSurroundingText(request.before, request.after,
                InputConnection.GET_TEXT_WITH_STYLES) ?: return@capture null
            if (epoch != editorEpoch || ic !== currentInputConnection) return@capture null
            val text = surrounding.text
            val span = if (text is Spanned) speechComposingSpan(text) else -1 to -1
            PersonalizationContextSnapshot.Window(text.toString(), surrounding.offset,
                surrounding.selectionStart, surrounding.selectionEnd, span.first, span.second)
        }
    }

    override fun onCreate() {
        fcitx = FcitxDaemon.connect(javaClass.name)
        lifecycleScope.launch {
            jobs.consumeEach { it.join() }
        }
        lifecycleScope.launch {
            fcitx.runImmediately { eventFlow }.collect {
                handleFcitxEvent(it)
            }
        }
        pkgNameCache = PackageNameCache(this)
        recreateInputViewPrefs.forEach {
            it.registerOnChangeListener(recreateInputViewListener)
        }
        prefs.candidates.registerOnChangeListener(recreateCandidatesViewListener)
        ThemeManager.addOnChangedListener(onThemeChangeListener)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            postFcitxJob {
                SubtypeManager.syncWith(enabledIme())
            }
        }
        super.onCreate()
        decorView = window.window!!.decorView
        contentView = decorView.findViewById(android.R.id.content)
        lastKnownConfig = resources.configuration
    }

    private fun handleFcitxEvent(event: FcitxEvent<*>) {
        if (speechFcitxIsolated && (event is FcitxEvent.CommitStringEvent ||
                    event is FcitxEvent.ClientPreeditEvent || event is FcitxEvent.DeleteSurroundingEvent ||
                    event is FcitxEvent.KeyEvent)) return
        when (event) {
            is FcitxEvent.CommitStringEvent -> {
                commitText(event.data.text, event.data.cursor)
            }
            is FcitxEvent.KeyEvent -> event.data.let event@{
                if (it.states.virtual) {
                    // KeyEvent from virtual keyboard
                    when (it.sym.sym) {
                        FcitxKeyMapping.FcitxKey_BackSpace -> handleBackspaceKey()
                        FcitxKeyMapping.FcitxKey_Return -> handleReturnKey()
                        FcitxKeyMapping.FcitxKey_Left -> handleArrowKey(KeyEvent.KEYCODE_DPAD_LEFT)
                        FcitxKeyMapping.FcitxKey_Right -> handleArrowKey(KeyEvent.KEYCODE_DPAD_RIGHT)
                        else -> if (it.unicode > 0) {
                            commitText(Character.toString(it.unicode))
                        } else {
                            Timber.w("Unhandled Virtual KeyEvent: $it")
                        }
                    }
                } else {
                    // KeyEvent from physical keyboard (or input method engine forwardKey)
                    // use cached event if available
                    cachedKeyEvents.remove(it.timestamp)?.let { keyEvent ->
                        /**
                         * intercept the KeyEvent which would cause the default [android.text.method.QwertyKeyListener]
                         * to show a Gingerbread-style CharacterPickerDialog
                         */
                        if (keyEvent.unicodeChar == KeyCharacterMap.PICKER_DIALOG_INPUT.code) {
                            currentInputConnection?.sendKeyEvent(
                                KeyEvent(
                                    keyEvent.downTime, keyEvent.eventTime,
                                    keyEvent.action, keyEvent.keyCode,
                                    keyEvent.repeatCount, keyEvent.metaState, -1,
                                    keyEvent.scanCode, keyEvent.flags, keyEvent.source
                                )
                            )
                            return@event
                        }
                        currentInputConnection?.sendKeyEvent(keyEvent)
                        if (KeyEvent.isModifierKey(keyEvent.keyCode)) {
                            when (keyEvent.action) {
                                KeyEvent.ACTION_DOWN -> {
                                    // save current metaState when modifier key down
                                    lastMetaState = keyEvent.metaState
                                }
                                KeyEvent.ACTION_UP -> {
                                    // only clear metaState that would be missing when this modifier key up
                                    currentInputConnection?.clearMetaKeyStates(lastMetaState xor keyEvent.metaState)
                                    lastMetaState = keyEvent.metaState
                                }
                            }
                        }
                        return@event
                    }
                    // simulate key event
                    val keyCode = it.sym.keyCode
                    if (keyCode != KeyEvent.KEYCODE_UNKNOWN) {
                        // recognized keyCode
                        val eventTime = SystemClock.uptimeMillis()
                        if (it.up) {
                            sendUpKeyEvent(eventTime, keyCode, it.states.metaState)
                        } else {
                            sendDownKeyEvent(eventTime, keyCode, it.states.metaState)
                        }
                    } else {
                        // no matching keyCode, commit character once on key down
                        if (!it.up && it.unicode > 0) {
                            commitText(Character.toString(it.unicode))
                        } else {
                            Timber.w("Unhandled Fcitx KeyEvent: $it")
                        }
                    }
                }
            }
            is FcitxEvent.ClientPreeditEvent -> {
                updateComposingText(event.data)
            }
            is FcitxEvent.DeleteSurroundingEvent -> {
                val (before, after) = event.data
                handleDeleteSurrounding(before, after)
            }
            is FcitxEvent.IMChangeEvent -> {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                    val im = event.data.uniqueName
                    val subtype = SubtypeManager.subtypeOf(im) ?: return
                    skipNextSubtypeChange = im
                    // [^1]: notify system that input method subtype has changed
                    switchInputMethod(InputMethodUtil.componentName, subtype)
                }
                if (inputDeviceMgr.evaluateOnInputMethodActivate()) {
                    showStatusIcon(StatusIconMapping.fromEntry(event.data))
                }
            }
            is FcitxEvent.SwitchInputMethodEvent -> {
                val (reason) = event.data
                if (reason != FcitxEvent.SwitchInputMethodEvent.Reason.CapabilityChanged &&
                    reason != FcitxEvent.SwitchInputMethodEvent.Reason.Other
                ) {
                    if (inputDeviceMgr.evaluateOnInputMethodSwitch()) {
                        // show inputView for [CandidatesView] when input method switched by user
                        forceShowSelf()
                    }
                }
            }
            else -> {}
        }
    }

    private fun handleDeleteSurrounding(before: Int, after: Int) {
        val ic = currentInputConnection ?: return
        if (before > 0) {
            selection.predictOffset(-before)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            ic.deleteSurroundingTextInCodePoints(before, after)
        } else {
            ic.deleteSurroundingText(before, after)
        }
    }

    private fun handleBackspaceKey() {
        val lastSelection = selection.latest
        if (lastSelection.isNotEmpty()) {
            selection.predict(lastSelection.start)
        } else if (lastSelection.start > 0) {
            selection.predictOffset(-1)
        }
        // In practice nobody (apart from ourselves) would set `privateImeOptions` to our
        // `DeleteSurroundingFlag`, leading to a behavior of simulating backspace key pressing
        // in almost every EditText.
        if (currentInputEditorInfo.privateImeOptions != DeleteSurroundingFlag ||
            currentInputEditorInfo.inputType and InputType.TYPE_MASK_CLASS == InputType.TYPE_NULL
        ) {
            sendDownUpKeyEvents(KeyEvent.KEYCODE_DEL)
            return
        }
        if (lastSelection.isEmpty()) {
            if (lastSelection.start <= 0) {
                sendDownUpKeyEvents(KeyEvent.KEYCODE_DEL)
                return
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                currentInputConnection.deleteSurroundingTextInCodePoints(1, 0)
            } else {
                currentInputConnection.deleteSurroundingText(1, 0)
            }
        } else {
            currentInputConnection.commitText("", 0)
        }
    }

    fun performReturnAction() {
        if (asrController.state.isActive) cancelAsr()
        handleReturnKey()
    }

    private fun handleReturnKey() {
        currentInputEditorInfo.run {
            if (inputType and InputType.TYPE_MASK_CLASS == InputType.TYPE_NULL ||
                imeOptions.hasFlag(EditorInfo.IME_FLAG_NO_ENTER_ACTION)
            ) {
                sendDownUpKeyEvents(KeyEvent.KEYCODE_ENTER)
                return
            }
            if (actionLabel?.isNotEmpty() == true && actionId != EditorInfo.IME_ACTION_UNSPECIFIED) {
                currentInputConnection.performEditorAction(actionId)
                return
            }
            when (val action = imeOptions and EditorInfo.IME_MASK_ACTION) {
                EditorInfo.IME_ACTION_UNSPECIFIED,
                EditorInfo.IME_ACTION_NONE -> sendDownUpKeyEvents(KeyEvent.KEYCODE_ENTER)
                else -> currentInputConnection.performEditorAction(action)
            }
        }
    }

    private fun handleArrowKey(keyCode: Int) {
        val type = currentInputEditorInfo.inputType and InputType.TYPE_MASK_CLASS
        val variation = currentInputEditorInfo.inputType and InputType.TYPE_MASK_VARIATION
        if (type == InputType.TYPE_NULL ||
            // confirm URL suggestion in browser location bar, see also https://bugzilla.mozilla.org/show_bug.cgi?id=1999915
            type == InputType.TYPE_CLASS_TEXT && variation == InputType.TYPE_TEXT_VARIATION_URI
        ) {
            sendDownUpKeyEvents(keyCode)
            return
        }
        val (start, end) = currentInputSelection
        val offset = if (start == end) 1 else 0
        val target = when (keyCode) {
            KeyEvent.KEYCODE_DPAD_LEFT -> start - offset
            KeyEvent.KEYCODE_DPAD_RIGHT -> end + offset
            else -> return
        }
        currentInputConnection.setSelection(target, target)
    }

    fun commitText(text: String, cursor: Int = -1) {
        if (speechDraft != null) cancelAsr()
        val ic = currentInputConnection ?: return
        // when composing text equals commit content, finish composing text as-is
        if (composing.isNotEmpty() && composingText.toString() == text) {
            val c = if (cursor == -1) text.length else cursor
            val target = composing.start + c
            resetComposingState()
            ic.withBatchEdit {
                if (selection.current.start != target) {
                    selection.predict(target)
                    ic.setSelection(target, target)
                }
                ic.finishComposingText()
            }
            return
        }
        // committed text should replace composing (if any), replace selected range (if any),
        // or simply prepend before cursor
        val start = if (composing.isEmpty()) selection.latest.start else composing.start
        resetComposingState()
        if (cursor == -1) {
            selection.predict(start + text.length)
            ic.commitText(text, 1)
        } else {
            val target = start + cursor
            selection.predict(target)
            ic.withBatchEdit {
                commitText(text, 1)
                setSelection(target, target)
            }
        }
    }

    private fun sendDownKeyEvent(eventTime: Long, keyEventCode: Int, metaState: Int = 0) {
        currentInputConnection?.sendKeyEvent(
            KeyEvent(
                eventTime,
                eventTime,
                KeyEvent.ACTION_DOWN,
                keyEventCode,
                0,
                metaState,
                KeyCharacterMap.VIRTUAL_KEYBOARD,
                ScancodeMapping.keyCodeToScancode(keyEventCode),
                KeyEvent.FLAG_SOFT_KEYBOARD or KeyEvent.FLAG_KEEP_TOUCH_MODE
            )
        )
    }

    private fun sendUpKeyEvent(eventTime: Long, keyEventCode: Int, metaState: Int = 0) {
        currentInputConnection?.sendKeyEvent(
            KeyEvent(
                eventTime,
                SystemClock.uptimeMillis(),
                KeyEvent.ACTION_UP,
                keyEventCode,
                0,
                metaState,
                KeyCharacterMap.VIRTUAL_KEYBOARD,
                ScancodeMapping.keyCodeToScancode(keyEventCode),
                KeyEvent.FLAG_SOFT_KEYBOARD or KeyEvent.FLAG_KEEP_TOUCH_MODE
            )
        )
    }

    fun deleteSelection() {
        if (asrController.state.isActive) cancelAsr()
        val lastSelection = selection.latest
        if (lastSelection.isEmpty()) return
        selection.predict(lastSelection.start)
        currentInputConnection?.commitText("", 1)
    }

    fun sendCombinationKeyEvents(
        keyEventCode: Int,
        alt: Boolean = false,
        ctrl: Boolean = false,
        shift: Boolean = false
    ) {
        if (asrController.state.isActive) cancelAsr()
        var metaState = 0
        if (alt) metaState = KeyEvent.META_ALT_ON or KeyEvent.META_ALT_LEFT_ON
        if (ctrl) metaState = metaState or KeyEvent.META_CTRL_ON or KeyEvent.META_CTRL_LEFT_ON
        if (shift) metaState = metaState or KeyEvent.META_SHIFT_ON or KeyEvent.META_SHIFT_LEFT_ON
        val eventTime = SystemClock.uptimeMillis()
        if (alt) sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_ALT_LEFT)
        if (ctrl) sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_CTRL_LEFT)
        if (shift) sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_SHIFT_LEFT)
        sendDownKeyEvent(eventTime, keyEventCode, metaState)
        sendUpKeyEvent(eventTime, keyEventCode, metaState)
        if (shift) sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_SHIFT_LEFT)
        if (ctrl) sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_CTRL_LEFT)
        if (alt) sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_ALT_LEFT)
    }

    fun applySelectionOffset(offsetStart: Int, offsetEnd: Int = 0) {
        if (asrController.state.isActive) cancelAsr()
        val lastSelection = selection.latest
        currentInputConnection?.also {
            val start = max(lastSelection.start + offsetStart, 0)
            val end = max(lastSelection.end + offsetEnd, 0)
            if (start > end) return
            selection.predict(start, end)
            it.setSelection(start, end)
        }
    }

    fun cancelSelection() {
        if (asrController.state.isActive) cancelAsr()
        val lastSelection = selection.latest
        if (lastSelection.isEmpty()) return
        val end = lastSelection.end
        selection.predict(end)
        currentInputConnection?.setSelection(end, end)
    }

    private lateinit var lastKnownConfig: Configuration

    override fun onConfigurationChanged(newConfig: Configuration) {
        postFcitxJob { reset() }
        /**
         * skip keyboard|keyboardHidden changes, because we have [inputDeviceMgr]
         * skip uiMode (system light/dark mode) changes, because we have [onThemeChangeListener]
         * to replace InputView(s) when needed
         * [android.inputmethodservice.InputMethodService.onConfigurationChanged] would call
         * resetStateForNewConfiguration() which calls initViews() causes InputView(s) to be replaced again
         * https://android.googlesource.com/platform/frameworks/base/+/refs/tags/android-15.0.0_r36/core/java/android/inputmethodservice/InputMethodService.java#1984
         */
        val f = ActivityInfo.CONFIG_KEYBOARD or
                ActivityInfo.CONFIG_KEYBOARD_HIDDEN or
                ActivityInfo.CONFIG_UI_MODE
        val diff = lastKnownConfig.diff(newConfig)
        Timber.d("onConfigurationChanged diff=$diff")
        /**
         * perform `super.onConfigurationChanged` only when `newConfig` diff fall outside "skipped" flags
         * we have to calculate the mask ourselves because nobody knows how `handledConfigChanges` works
         * https://android.googlesource.com/platform/frameworks/base/+/refs/tags/android-15.0.0_r36/core/java/android/inputmethodservice/InputMethodService.java#1876
         */
        if (diff and f != diff) {
            super.onConfigurationChanged(newConfig)
        }
        lastKnownConfig = newConfig
    }

    override fun onWindowShown() {
        super.onWindowShown()
        try {
            highlightColor = styledColor(android.R.attr.colorAccent).alpha(0.4f)
        } catch (_: Exception) {
            Timber.w("Device does not support android.R.attr.colorAccent which it should have.")
        }
        InputFeedbacks.syncSystemPrefs()
    }

    override fun onCreateInputView(): View? {
        replaceInputViews(ThemeManager.activeTheme)
        // We will call `setInputView` by ourselves. This is fine.
        return null
    }

    override fun setInputView(view: View) {
        super.setInputView(view)
        // input method layout has not changed in 11 years:
        // https://android.googlesource.com/platform/frameworks/base/+/ae3349e1c34f7aceddc526cd11d9ac44951e97b6/core/res/res/layout/input_method.xml
        // expand inputArea to fullscreen
        contentView.findViewById<FrameLayout>(android.R.id.inputArea)
            .updateLayoutParams<ViewGroup.LayoutParams> {
                height = ViewGroup.LayoutParams.MATCH_PARENT
            }
        /**
         * expand InputView to fullscreen, since [android.inputmethodservice.InputMethodService.setInputView]
         * would set InputView's height to [ViewGroup.LayoutParams.WRAP_CONTENT]
         */
        view.updateLayoutParams<ViewGroup.LayoutParams> {
            height = ViewGroup.LayoutParams.MATCH_PARENT
        }
    }

    override fun onConfigureWindow(win: Window, isFullscreen: Boolean, isCandidatesOnly: Boolean) {
        win.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
    }

    private var inputViewLocation = intArrayOf(0, 0)

    override fun onComputeInsets(outInsets: Insets) {
        if (inputDeviceMgr.isVirtualKeyboard) {
            inputView?.keyboardView?.getLocationInWindow(inputViewLocation)
            outInsets.apply {
                contentTopInsets = inputViewLocation[1]
                visibleTopInsets = inputViewLocation[1]
                touchableInsets = Insets.TOUCHABLE_INSETS_VISIBLE
            }
        } else {
            val n = decorView.findViewById<View>(android.R.id.navigationBarBackground)?.height ?: 0
            val h = decorView.height - n
            outInsets.apply {
                contentTopInsets = h
                visibleTopInsets = h
                touchableInsets = Insets.TOUCHABLE_INSETS_VISIBLE
            }
        }
    }

    // always show InputView since we delegate CandidatesView's visibility to it
    @SuppressLint("MissingSuperCall")
    override fun onEvaluateInputViewShown() = true

    fun superEvaluateInputViewShown() = super.onEvaluateInputViewShown()

    override fun onEvaluateFullscreenMode() = false

    private fun forwardKeyEvent(event: KeyEvent): Boolean {
        // reason to use a self increment index rather than timestamp:
        // KeyUp and KeyDown events actually can happen on the same time
        val timestamp = cachedKeyEventIndex++
        cachedKeyEvents.put(timestamp, event)
        val sym = KeySym.fromKeyEvent(event)
        if (sym != null) {
            val states = KeyStates.fromKeyEvent(event)
            val up = event.action == KeyEvent.ACTION_UP
            postFcitxJob {
                sendKey(sym, states, event.scanCode, up, timestamp)
            }
            return true
        }
        Timber.d("Skipped KeyEvent: $event")
        return false
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (asrController.state.isActive) cancelAsr()
        // request to show floating CandidatesView when pressing physical keyboard
        if (inputDeviceMgr.evaluateOnKeyDown(event, this)) {
            postFcitxJob {
                focus(true)
            }
            forceShowSelf()
        }
        return forwardKeyEvent(event) || super.onKeyDown(keyCode, event)
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        if (asrController.state.isActive) cancelAsr()
        return forwardKeyEvent(event) || super.onKeyUp(keyCode, event)
    }

    // Added in API level 14, deprecated in 29
    // it's needed because editors still use it even on API 36
    @Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")
    override fun onViewClicked(focusChanged: Boolean) {
        if (asrController.state.isActive) cancelAsr()
        super.onViewClicked(focusChanged)
        inputDeviceMgr.evaluateOnViewClicked(this)
    }

    @RequiresApi(34)
    override fun onUpdateEditorToolType(toolType: Int) {
        super.onUpdateEditorToolType(toolType)
        inputDeviceMgr.evaluateOnUpdateEditorToolType(toolType, this)
    }

    private var firstBindInput = true

    override fun onBindInput() {
        personalizationReady = false
        personalizationEditor = null
        editorEpoch++
        val uid = currentInputBinding.uid
        val pkgName = pkgNameCache.forUid(uid)
        Timber.d("onBindInput: uid=$uid pkg=$pkgName")
        postFcitxJob {
            // ensure InputContext has been created before focusing it
            activate(uid, pkgName)
        }
        if (firstBindInput) {
            firstBindInput = false
            // only use input method from subtype for the first `onBindInput`, because
            // 1. fcitx has `ShareInputState` option, thus reading input method from subtype
            //    everytime would ruin `ShareInputState=Program`
            // 2. im from subtype should be read once, when user changes input method from other
            //    app to a subtype of ours via system input method picker (on 34+)
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                val subtype = inputMethodManager.currentInputMethodSubtype ?: return
                val im = SubtypeManager.inputMethodOf(subtype)
                postFcitxJob {
                    activateIme(im)
                }
            }
        }
    }

    /**
     * When input method changes internally (eg. via language switch key or keyboard shortcut),
     * we want to notify system that subtype has changed (see [^1]), then ignore the incoming
     * [onCurrentInputMethodSubtypeChanged] callback.
     * Input method should only be changed when user changes subtype in system input method picker
     * manually.
     */
    private var skipNextSubtypeChange: String? = null

    override fun onCurrentInputMethodSubtypeChanged(newSubtype: InputMethodSubtype) {
        super.onCurrentInputMethodSubtypeChanged(newSubtype)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            val im = SubtypeManager.inputMethodOf(newSubtype)
            Timber.d("onCurrentInputMethodSubtypeChanged: im=$im")
            // don't change input method if this "subtype change" was our notify to system
            // see [^1]
            if (skipNextSubtypeChange == im) {
                skipNextSubtypeChange = null
                return
            }
            postFcitxJob {
                activateIme(im)
            }
        }
    }

    override fun onStartInput(attribute: EditorInfo, restarting: Boolean) {
        // Android may already expose the new InputConnection here. Invalidate before cleanup.
        editorEpoch++
        personalizationReady = false
        personalizationEditor = null
        // Invalidate before cancelAsr can enqueue any engine operation for this field.
        refreshPersonalizationContext()
        cancelAsr()
        // update selection as soon as possible
        // sometimes when restarting input, onUpdateSelection happens before onStartInput, and
        // initialSel{Start,End} is outdated. but it's the client app's responsibility to send
        // right cursor position, try to workaround this would simply introduce more bugs.
        selection.resetTo(attribute.initialSelStart, attribute.initialSelEnd)
        resetComposingState()
        val flags = CapabilityFlags.fromEditorInfo(attribute)
        capabilityFlags = flags
        // EditorInfo may change between onStartInput and onStartInputView
        inputDeviceMgr.notifyOnStartInput(attribute)
        Timber.d("onStartInput: initialSel=${selection.current}, restarting=$restarting")
        val isNullType = attribute.isTypeNull()
        // wait until InputContext created/activated
        val epoch = editorEpoch
        val editor = currentInputConnection
        val invalid = capturePersonalizationContext()
        personalizationBarrierRevision = invalid.revision
        val initialized = enqueueFcitxJob {
            sendPersonalizationContext(invalid)
            if (restarting) {
                // when input restarts in the same editor, focus out to clear previous state
                focus(false)
                // try focus out before changing CapabilityFlags,
                // to avoid confusing state of different text fields
            }
            // EditorInfo can be different in onStartInput and onStartInputView,
            // especially in browsers
            setCapFlags(flags)
            // for hardware keyboard, focus to allow switching input methods before onStartInputView
            if (!isNullType) {
                focus(true)
            }
        }
        lifecycleScope.launch {
            // No editor text is read until native invalidation and privacy flags have completed.
            initialized.join()
            if (initialized.isCancelled) return@launch
            if (epoch == editorEpoch && editor === currentInputConnection &&
                invalid.revision == personalizationBarrierRevision) {
                personalizationEditor = editor
                personalizationReady = true
                refreshPersonalizationContext()
            }
        }
    }

    override fun onStartInputView(info: EditorInfo, restarting: Boolean) {
        Timber.d("onStartInputView: restarting=$restarting")
        val flags = CapabilityFlags.fromEditorInfo(info)
        capabilityFlags = flags
        personalizationReady = false
        val epoch = editorEpoch
        val editor = currentInputConnection
        val invalid = capturePersonalizationContext()
        personalizationBarrierRevision = invalid.revision
        val initialized = enqueueFcitxJob {
            sendPersonalizationContext(invalid)
            setCapFlags(flags)
            focus(true)
        }
        lifecycleScope.launch {
            initialized.join()
            if (initialized.isCancelled) return@launch
            if (epoch == editorEpoch && editor === currentInputConnection &&
                invalid.revision == personalizationBarrierRevision) {
                personalizationEditor = editor
                personalizationReady = true
                refreshPersonalizationContext()
            }
        }
        if (inputDeviceMgr.evaluateOnStartInputView(info, this)) {
            // because onStartInputView will always be called after onStartInput,
            // editorInfo and capFlags should be up-to-date
            inputView?.startInput(info, capabilityFlags, restarting)
        } else {
            if (currentInputConnection?.monitorCursorAnchor() != true) {
                if (!decorLocationUpdated) {
                    updateDecorLocation()
                }
                // anchor CandidatesView to bottom-left corner in case InputConnection does not
                // support monitoring CursorAnchorInfo
                candidatesView?.updateCursorAnchor(contentSize)
            }
            showStatusIcon(StatusIconMapping.fromEntry(fcitx.runImmediately { inputMethodEntryCached }))
        }
    }

    override fun onUpdateSelection(
        oldSelStart: Int,
        oldSelEnd: Int,
        newSelStart: Int,
        newSelEnd: Int,
        candidatesStart: Int,
        candidatesEnd: Int
    ) {
        // onUpdateSelection can left behind when user types quickly enough, eg. long press backspace
        cursorUpdateIndex += 1
        Timber.d("onUpdateSelection: old=[$oldSelStart,$oldSelEnd] new=[$newSelStart,$newSelEnd] cand=[$candidatesStart,$candidatesEnd]")
        val speech = speechDraft
        if (speech != null) {
            val cursor = SpeechDraftSession.Cursor(newSelStart, newSelEnd, candidatesStart, candidatesEnd)
            when (speech.cursorAction(cursor,
                selection.latest.rangeEquals(newSelStart, newSelEnd) ||
                    selection.current.rangeEquals(newSelStart, newSelEnd))) {
                SpeechDraftSession.CursorAction.Accept -> {
                    // Program-generated callbacks are acknowledgements, not user edits.
                    // Never restore a dropped speech span through the pinyin cursor path.
                    selection.consume(newSelStart, newSelEnd)
                }
                SpeechDraftSession.CursorAction.Cancel -> {
                    // Delete only a span still verifiable in this editor, then restore the user's cursor.
                    selection.resetTo(newSelStart, newSelEnd)
                    releaseSpeechDraft(preserveSelection = true)
                    cancelAsr()
                }
            }
            inputView?.updateSelection(newSelStart, newSelEnd)
            refreshPersonalizationContext()
            return
        }
        // Verify callback coordinates before cursor/reset jobs. A predicted preedit acknowledgement
        // keeps its reliable left context; a selection or stale coordinate publishes invalidity.
        val snapshot = capturePersonalizationContext(newSelStart, newSelEnd)
        enqueueFcitxJob { sendPersonalizationContext(snapshot) }
        handleCursorUpdate(
            newSelStart,
            newSelEnd,
            candidatesStart,
            candidatesEnd,
            cursorUpdateIndex
        )
        inputView?.updateSelection(newSelStart, newSelEnd)
        refreshPersonalizationContext()
    }

    private val contentSize = floatArrayOf(0f, 0f)
    private val decorLocation = floatArrayOf(0f, 0f)
    private val decorLocationInt = intArrayOf(0, 0)
    private var decorLocationUpdated = false

    private fun updateDecorLocation() {
        contentSize[0] = contentView.width.toFloat()
        contentSize[1] = contentView.height.toFloat()
        decorView.getLocationOnScreen(decorLocationInt)
        decorLocation[0] = decorLocationInt[0].toFloat()
        decorLocation[1] = decorLocationInt[1].toFloat()
        // contentSize and decorLocation can be completely wrong,
        // when measuring right after the very first onStartInputView() of an IMS' lifecycle
        if (contentSize[0] > 0 && contentSize[1] > 0) {
            decorLocationUpdated = true
        }
    }

    private val anchorPosition = floatArrayOf(0f, 0f, 0f, 0f)

    override fun onUpdateCursorAnchorInfo(info: CursorAnchorInfo) {
        val bounds = info.getCharacterBounds(0)
        if (bounds != null) {
            // anchor to start of composing span instead of insertion mark if available
            val horizontal =
                if (candidatesView?.layoutDirection == View.LAYOUT_DIRECTION_RTL) bounds.right else bounds.left
            anchorPosition[0] = horizontal
            anchorPosition[1] = bounds.bottom
            anchorPosition[2] = horizontal
            anchorPosition[3] = bounds.top
        } else {
            anchorPosition[0] = info.insertionMarkerHorizontal
            anchorPosition[1] = info.insertionMarkerBottom
            anchorPosition[2] = info.insertionMarkerHorizontal
            anchorPosition[3] = info.insertionMarkerTop
        }
        // avoid calling `decorView.getLocationOnScreen` repeatedly
        if (!decorLocationUpdated) {
            updateDecorLocation()
        }
        if (anchorPosition.any(Float::isNaN)) {
            // anchor candidates view to bottom-left corner in case CursorAnchorInfo is invalid
            candidatesView?.updateCursorAnchor(contentSize)
            return
        }
        // params of `Matrix.mapPoints` must be [x0, y0, x1, y1]
        info.matrix.mapPoints(anchorPosition)
        val (xOffset, yOffset) = decorLocation
        anchorPosition[0] -= xOffset
        anchorPosition[1] -= yOffset
        anchorPosition[2] -= xOffset
        anchorPosition[3] -= yOffset
        candidatesView?.updateCursorAnchor(anchorPosition, contentSize)
    }

    private fun handleCursorUpdate(
        newSelStart: Int,
        newSelEnd: Int,
        newComposingStart: Int,
        newComposingEnd: Int,
        updateIndex: Int
    ) {
        if (selection.consume(newSelStart, newSelEnd)) {
            // try restore composing range in case it was dropped by InputFilter
            // but only when prediction matches, since InputFilter can also change editor content
            // ref:
            // https://android.googlesource.com/platform/frameworks/base/+/refs/tags/android-15.0.0_r36/core/java/android/widget/Editor.java#2083
            // https://android.googlesource.com/platform/frameworks/base/+/refs/tags/android-15.0.0_r36/core/java/android/widget/TextView.java#7351
            if (newComposingStart == -1 && newComposingEnd == -1 && composing.isNotEmpty()) {
                currentInputConnection?.setComposingRegion(composing.start, composing.end)
            }
            return // do nothing if prediction matches
        } else {
            // cursor update can't match any prediction: it's treated as a user input
            selection.resetTo(newSelStart, newSelEnd)
        }
        // skip selection range update, we only care about selection cursor (zero width) here
        if (newSelStart != newSelEnd) return
        // do reset if composing is empty && input panel is not empty
        if (composing.isEmpty()) {
            postFcitxJob {
                if (!isEmpty()) {
                    Timber.d("handleCursorUpdate: reset")
                    reset()
                }
            }
            return
        }
        // check if cursor inside composing text
        if (composing.contains(newSelStart)) {
            if (ignoreSystemCursor) return
            // fcitx cursor position is relative to client preedit (composing text)
            val position = newSelStart - composing.start
            // move fcitx cursor when cursor position changed
            if (position != composingText.cursor) {
                // cursor in InvokeActionEvent counts by "UTF-8 characters"
                val codePointPosition = composingText.codePointCountUntil(position)
                postFcitxJob {
                    if (updateIndex != cursorUpdateIndex) return@postFcitxJob
                    Timber.d("handleCursorUpdate: move fcitx cursor to $codePointPosition")
                    moveCursor(codePointPosition)
                }
            }
        } else {
            Timber.d("handleCursorUpdate: focus out/in")
            resetComposingState()
            // cursor outside composing range, finish composing as-is
            currentInputConnection?.finishComposingText()
            // `fcitx.reset()` here would commit preedit after new cursor position
            // since we have `ClientUnfocusCommit`, focus out and in would do the trick
            postFcitxJob {
                focusOutIn()
            }
        }
    }

    // because setComposingText(text, cursor) can only put cursor at end of composing,
    // sometimes onUpdateSelection would receive event with wrong cursor position.
    // those events need to be filtered.
    // because of https://android.googlesource.com/platform/frameworks/base.git/+/refs/tags/android-11.0.0_r45/core/java/android/view/inputmethod/BaseInputConnection.java#851
    // it's not possible to set cursor inside composing text
    private fun updateComposingText(text: FormattedText) {
        val ic = currentInputConnection ?: return
        val lastSelection = selection.latest
        ic.beginBatchEdit()
        if (composingText.spanEquals(text)) {
            // composing text content is up-to-date
            // update cursor only when it's not empty AND cursor position is valid
            if (text.length > 0 && text.cursor >= 0) {
                val p = text.cursor + composing.start
                if (p != lastSelection.start) {
                    Timber.d("updateComposingText: set Android selection ($p, $p)")
                    ic.setSelection(p, p)
                    selection.predict(p)
                }
            }
        } else {
            // composing text content changed
            Timber.d("updateComposingText: '$text' lastSelection=$lastSelection")
            if (text.isEmpty()) {
                if (composing.isEmpty()) {
                    // do not reset saved selection range when incoming composing
                    // and saved composing range are both empty:
                    // composing.start is invalid when it's empty.
                    selection.predict(lastSelection.start)
                } else {
                    // clear composing text, put cursor at start of original composing
                    selection.predict(composing.start)
                    composing.clear()
                }
                ic.setComposingText("", 1)
            } else {
                val start = if (composing.isEmpty()) lastSelection.start else composing.start
                composing.update(start, start + text.length)
                // skip cursor reposition when:
                // - preedit cursor is at the end
                // - cursor position is invalid
                if (text.cursor == text.length || text.cursor < 0) {
                    selection.predict(composing.end)
                    ic.setComposingText(text.toSpannedString(highlightColor), 1)
                } else {
                    val p = text.cursor + composing.start
                    selection.predict(p)
                    ic.setComposingText(text.toSpannedString(highlightColor), 1)
                    ic.setSelection(p, p)
                }
            }
            Timber.d("updateComposingText: composing=$composing")
        }
        composingText = text
        ic.endBatchEdit()
    }

    /**
     * Finish composing text and leave cursor position as-is.
     * Also updates internal composing state of [FcitxInputMethodService].
     */
    fun finishComposing() {
        if (speechDraft != null) cancelAsr()
        val ic = currentInputConnection ?: return
        if (composing.isEmpty()) return
        composing.clear()
        composingText = FormattedText.Empty
        ic.finishComposingText()
    }

    @SuppressLint("RestrictedApi")
    @RequiresApi(Build.VERSION_CODES.R)
    override fun onCreateInlineSuggestionsRequest(uiExtras: Bundle): InlineSuggestionsRequest? {
        // ignore inline suggestion when disabled by user || using physical keyboard with floating candidates view
        if (!inlineSuggestions || !inputDeviceMgr.isVirtualKeyboard) return null
        val theme = ThemeManager.activeTheme
        val chipDrawable =
            if (theme.isDark) R.drawable.bkg_inline_suggestion_dark else R.drawable.bkg_inline_suggestion_light
        val chipBg = Icon.createWithResource(this, chipDrawable).setTint(theme.keyTextColor)
        val style = InlineSuggestionUi.newStyleBuilder()
            .setSingleIconChipStyle(
                ViewStyle.Builder()
                    .setBackgroundColor(Color.TRANSPARENT)
                    .setPadding(0, 0, 0, 0)
                    .build()
            )
            .setChipStyle(
                ViewStyle.Builder()
                    .setBackground(chipBg)
                    .setPadding(dp(10), 0, dp(10), 0)
                    .build()
            )
            .setTitleStyle(
                TextViewStyle.Builder()
                    .setLayoutMargin(dp(4), 0, dp(4), 0)
                    .setTextColor(theme.keyTextColor)
                    .setTextSize(14f)
                    .build()
            )
            .setSubtitleStyle(
                TextViewStyle.Builder()
                    .setTextColor(theme.altKeyTextColor)
                    .setTextSize(12f)
                    .build()
            )
            .setStartIconStyle(
                ImageViewStyle.Builder()
                    .setTintList(ColorStateList.valueOf(theme.altKeyTextColor))
                    .build()
            )
            .setEndIconStyle(
                ImageViewStyle.Builder()
                    .setTintList(ColorStateList.valueOf(theme.altKeyTextColor))
                    .build()
            )
            .build()
        val styleBundle = UiVersions.newStylesBuilder()
            .addStyle(style)
            .build()
        val spec = InlinePresentationSpec
            .Builder(Size(0, 0), Size(Int.MAX_VALUE, Int.MAX_VALUE))
            .setStyle(styleBundle)
            .build()
        return InlineSuggestionsRequest.Builder(listOf(spec))
            .setMaxSuggestionCount(InlineSuggestionsRequest.SUGGESTION_COUNT_UNLIMITED)
            .build()
    }

    @RequiresApi(Build.VERSION_CODES.R)
    override fun onInlineSuggestionsResponse(response: InlineSuggestionsResponse): Boolean {
        if (!inlineSuggestions || !inputDeviceMgr.isVirtualKeyboard) return false
        return inputView?.handleInlineSuggestions(response) == true
    }

    override fun onFinishInputView(finishingInput: Boolean) {
        Timber.d("onFinishInputView: finishingInput=$finishingInput")
        personalizationReady = false
        personalizationEditor = null
        refreshPersonalizationContext()
        val wasSpeech = speechDraft?.ready == true
        if (this::decorView.isInitialized) cancelAsr()
        decorLocationUpdated = false
        inputDeviceMgr.onFinishInputView()
        currentInputConnection?.apply {
            // Failed/lost speech spans cannot safely be promoted to committed text on hide.
            if (!wasSpeech) finishComposingText()
            monitorCursorAnchor(false)
        }
        resetComposingState()
        val epoch = editorEpoch
        val editor = currentInputConnection
        val invalid = capturePersonalizationContext()
        personalizationBarrierRevision = invalid.revision
        val finished = enqueueFcitxJob {
            sendPersonalizationContext(invalid)
            focusOutIn()
        }
        if (!finishingInput) lifecycleScope.launch {
            finished.join()
            if (finished.isCancelled) return@launch
            if (epoch == editorEpoch && editor === currentInputConnection &&
                invalid.revision == personalizationBarrierRevision) {
                personalizationEditor = editor
                personalizationReady = true
                refreshPersonalizationContext()
            }
        }
        hideStatusIcon()
        showingDialog?.dismiss()
    }

    override fun onFinishInput() {
        Timber.d("onFinishInput")
        editorEpoch++
        personalizationReady = false
        personalizationEditor = null
        refreshPersonalizationContext()
        cancelAsr()
        postFcitxJob {
            focus(false)
        }
        capabilityFlags = CapabilityFlags.DefaultFlags
    }

    override fun onUnbindInput() {
        editorEpoch++
        personalizationReady = false
        personalizationEditor = null
        refreshPersonalizationContext()
        cancelAsr()
        cachedKeyEvents.evictAll()
        cachedKeyEventIndex = 0
        cursorUpdateIndex = 0
        // currentInputBinding can be null on some devices under some special Multi-screen mode
        val uid = currentInputBinding?.uid ?: return
        Timber.d("onUnbindInput: uid=$uid")
        postFcitxJob {
            deactivate(uid)
        }
    }

    override fun onDestroy() {
        if (this::decorView.isInitialized) cancelAsr()
        recreateInputViewPrefs.forEach {
            it.unregisterOnChangeListener(recreateInputViewListener)
        }
        prefs.candidates.unregisterOnChangeListener(recreateCandidatesViewListener)
        ThemeManager.removeOnChangedListener(onThemeChangeListener)
        super.onDestroy()
        // Fcitx might be used in super.onDestroy()
        FcitxDaemon.disconnect(javaClass.name)
    }

    private var showingDialog: Dialog? = null

    fun showDialog(dialog: Dialog) {
        showingDialog?.dismiss()
        dialog.window?.also {
            it.attributes.apply {
                token = decorView.windowToken
                type = WindowManager.LayoutParams.TYPE_APPLICATION_ATTACHED_DIALOG
            }
            it.addFlags(
                WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM or WindowManager.LayoutParams.FLAG_DIM_BEHIND
            )
            it.setDimAmount(styledFloat(android.R.attr.backgroundDimAmount))
        }
        dialog.setOnDismissListener {
            showingDialog = null
        }
        dialog.show()
        showingDialog = dialog
    }

    @Suppress("ConstPropertyName")
    companion object {
        const val DeleteSurroundingFlag = "org.fcitx.fcitx5.android.DELETE_SURROUNDING"
    }
}
