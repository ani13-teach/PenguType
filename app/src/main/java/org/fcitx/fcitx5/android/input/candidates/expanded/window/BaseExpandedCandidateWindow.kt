/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileCopyrightText: Copyright 2021-2025 Fcitx5 for Android Contributors
 */

package org.fcitx.fcitx5.android.input.candidates.expanded.window

import android.graphics.drawable.ShapeDrawable
import android.graphics.drawable.shapes.RectShape
import android.view.View
import androidx.lifecycle.lifecycleScope
import androidx.paging.Pager
import androidx.paging.PagingConfig
import androidx.recyclerview.widget.RecyclerView
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import org.fcitx.fcitx5.android.core.CandidateAction
import org.fcitx.fcitx5.android.core.FcitxEvent
import org.fcitx.fcitx5.android.daemon.launchOnReady
import org.fcitx.fcitx5.android.data.prefs.AppPrefs
import org.fcitx.fcitx5.android.input.bar.ExpandButtonStateMachine.BooleanKey.ExpandedCandidatesEmpty
import org.fcitx.fcitx5.android.input.bar.ExpandButtonStateMachine.TransitionEvent.ExpandedCandidatesAttached
import org.fcitx.fcitx5.android.input.bar.ExpandButtonStateMachine.TransitionEvent.ExpandedCandidatesDetached
import org.fcitx.fcitx5.android.input.bar.KawaiiBarComponent
import org.fcitx.fcitx5.android.input.broadcast.InputBroadcastReceiver
import org.fcitx.fcitx5.android.input.broadcast.ReturnKeyDrawableComponent
import org.fcitx.fcitx5.android.input.candidates.CandidateViewHolder
import org.fcitx.fcitx5.android.input.candidates.expanded.CandidateModeBar
import org.fcitx.fcitx5.android.input.candidates.expanded.CandidateTabActionsAdapter
import org.fcitx.fcitx5.android.input.candidates.expanded.CandidatesPagingSource
import org.fcitx.fcitx5.android.input.candidates.expanded.ExpandedCandidateLayout
import org.fcitx.fcitx5.android.input.candidates.expanded.PagingCandidateViewAdapter
import org.fcitx.fcitx5.android.input.candidates.horizontal.HorizontalCandidateComponent
import org.fcitx.fcitx5.android.input.dependency.fcitx
import org.fcitx.fcitx5.android.input.dependency.inputMethodService
import org.fcitx.fcitx5.android.input.dependency.inputView
import org.fcitx.fcitx5.android.input.dependency.theme
import org.fcitx.fcitx5.android.input.keyboard.CommonKeyActionListener
import org.fcitx.fcitx5.android.input.keyboard.KeyAction
import org.fcitx.fcitx5.android.input.keyboard.KeyActionListener
import org.fcitx.fcitx5.android.input.keyboard.KeyboardWindow
import org.fcitx.fcitx5.android.input.wm.InputWindow
import org.fcitx.fcitx5.android.input.wm.InputWindowManager
import org.mechdancer.dependency.manager.must
import splitties.dimensions.dp
import splitties.views.recyclerview.verticalLayoutManager
import kotlin.math.max

abstract class BaseExpandedCandidateWindow<T : BaseExpandedCandidateWindow<T>> :
    InputWindow.SimpleInputWindow<T>(), InputBroadcastReceiver {

    protected val service by manager.inputMethodService()
    protected val theme by manager.theme()
    protected val fcitx by manager.fcitx()
    protected val inputView by manager.inputView()
    private val commonKeyActionListener: CommonKeyActionListener by manager.must()
    private val bar: KawaiiBarComponent by manager.must()
    private val horizontalCandidate: HorizontalCandidateComponent by manager.must()
    private val windowManager: InputWindowManager by manager.must()
    private val returnKeyDrawable: ReturnKeyDrawableComponent by manager.must()

    protected val disableAnimation by AppPrefs.getInstance().advanced.disableAnimation

    private lateinit var candidateLayout: ExpandedCandidateLayout

    protected val dividerDrawable by lazy {
        ShapeDrawable(RectShape()).apply {
            val intrinsicSize = max(1, context.dp(1))
            intrinsicWidth = intrinsicSize
            intrinsicHeight = intrinsicSize
            paint.color = theme.dividerColor
        }
    }

    abstract fun onCreateCandidateLayout(): ExpandedCandidateLayout

    final override fun onCreateView(): View {
        candidateLayout = onCreateCandidateLayout().apply {
            scrollableTabs.apply {
                adapter = tabsAdapter
                layoutManager = verticalLayoutManager()
            }
            pinnedTabs.apply {
                adapter = pinnedTabsAdapter
                layoutManager = verticalLayoutManager()
            }
        }
        return candidateLayout
    }

    private val keyActionListener = KeyActionListener { it, source ->
        if (it is KeyAction.LayoutSwitchAction) {
            when (it.act) {
                ExpandedCandidateLayout.Keyboard.UpBtnLabel -> prevPage()
                ExpandedCandidateLayout.Keyboard.DownBtnLabel -> nextPage()
            }
        } else {
            commonKeyActionListener.listener.onKeyAction(it, source)
        }
    }

    abstract val adapter: PagingCandidateViewAdapter
    abstract val layoutManager: RecyclerView.LayoutManager

    protected open fun onPinyinPageChanged(enabled: Boolean) = Unit

    val tabsAdapter by lazy {
        object : CandidateTabActionsAdapter(theme, false) {
            override fun onTriggerTabAction(id: Int) {
                fcitx.launchOnReady { it.triggerCandidateListTabAction(id) }
            }
        }
    }

    val pinnedTabsAdapter by lazy {
        object : CandidateTabActionsAdapter(theme, true) {
            override fun onTriggerTabAction(id: Int) {
                fcitx.launchOnReady { it.triggerCandidateListTabAction(id) }
            }
        }
    }

    private var pinyinMainActions = emptyList<CandidateAction>()
    private var singleAction: CandidateAction? = null
    private var handwritingAction: CandidateAction? = null
    private var returnFromStrokeAction: CandidateAction? = null
    private var isStrokeMode = false
    private var pendingMode: CandidateModeBar.Mode? = null

    private fun splitTabs(actions: Array<CandidateAction>): List<List<CandidateAction>> {
        val sections = mutableListOf<MutableList<CandidateAction>>(mutableListOf())
        actions.forEach { action ->
            if (action.isSeparator) sections.add(mutableListOf())
            else sections.last() += action
        }
        return sections.filter { it.isNotEmpty() }
    }

    private fun triggerTabActions(actions: List<CandidateAction>) {
        if (actions.isEmpty()) return
        fcitx.launchOnReady { api ->
            actions.forEach { api.triggerCandidateListTabAction(it.id) }
        }
    }

    private fun requestMode(mode: CandidateModeBar.Mode) {
        if (isStrokeMode) {
            if (mode == CandidateModeBar.Mode.Handwriting) return
            pendingMode = mode
            returnFromStrokeAction?.let { triggerTabActions(listOf(it)) }
            return
        }
        when (mode) {
            CandidateModeBar.Mode.Frequency ->
                triggerTabActions(pinyinMainActions.filter { it.isCheckable && it.isChecked })
            CandidateModeBar.Mode.Single ->
                singleAction?.takeUnless { it.isChecked }?.let { triggerTabActions(listOf(it)) }
            CandidateModeBar.Mode.Handwriting ->
                handwritingAction?.let { triggerTabActions(listOf(it)) }
        }
    }

    private fun updateTabs(newTabs: Array<CandidateAction>) {
        val sections = splitTabs(newTabs)
        // Stable action IDs from PinyinTabbedCandidateList::ActionId.
        val isPinyinMain = sections.size == 3 &&
            sections[1].singleOrNull()?.let { it.id == -1 && it.isCheckable } == true &&
            sections[2].singleOrNull()?.id == -2
        val isPinyinStroke = sections.size == 2 && sections[1].singleOrNull()?.id == -8

        when {
            isPinyinMain -> {
                onPinyinPageChanged(true)
                isStrokeMode = false
                pinyinMainActions = sections[0] + sections[1]
                singleAction = sections[1][0]
                handwritingAction = sections[2][0]
                returnFromStrokeAction = null
                candidateLayout.modeBar.visibility = View.VISIBLE
                candidateLayout.modeBar.setMode(
                    if (singleAction?.isChecked == true) CandidateModeBar.Mode.Single
                    else CandidateModeBar.Mode.Frequency
                )
                tabsAdapter.updateTabs(sections[0])
                pinnedTabsAdapter.updateTabs(emptyList())
                candidateLayout.tabsContainer.visibility =
                    if (sections[0].isEmpty()) View.GONE else View.VISIBLE

                pendingMode?.let {
                    pendingMode = null
                    requestMode(it)
                }
            }
            isPinyinStroke -> {
                onPinyinPageChanged(true)
                isStrokeMode = true
                returnFromStrokeAction = sections[1][0]
                candidateLayout.modeBar.visibility = View.VISIBLE
                candidateLayout.modeBar.setMode(CandidateModeBar.Mode.Handwriting)
                tabsAdapter.updateTabs(sections[0])
                pinnedTabsAdapter.updateTabs(emptyList())
                candidateLayout.tabsContainer.visibility = View.VISIBLE
            }
            else -> {
                onPinyinPageChanged(false)
                isStrokeMode = false
                pendingMode = null
                candidateLayout.modeBar.visibility = View.GONE
                val tabs = newTabs.takeWhile { !it.isSeparator }
                val pinnedTabs = newTabs.drop(tabs.size + 1).filter { !it.isSeparator }
                candidateLayout.tabsContainer.visibility =
                    if (tabs.isEmpty() && pinnedTabs.isEmpty()) View.GONE else View.VISIBLE
                tabsAdapter.updateTabs(tabs)
                pinnedTabsAdapter.updateTabs(pinnedTabs)
            }
        }
    }

    private var offsetJob: Job? = null
    private var candidateTotal = -1

    private val candidatesPager by lazy {
        Pager(
            config = PagingConfig(
                pageSize = 48,
                enablePlaceholders = false
            ),
            pagingSourceFactory = {
                CandidatesPagingSource(
                    fcitx,
                    total = candidateTotal,
                    offset = adapter.offset
                )
            }
        )
    }
    private var candidatesSubmitJob: Job? = null

    abstract fun prevPage()

    abstract fun nextPage()

    override fun onAttached() {
        bar.expandButtonStateMachine.push(ExpandedCandidatesAttached)
        candidateLayout.embeddedKeyboard.also {
            it.onReturnDrawableUpdate(returnKeyDrawable.resourceId)
            it.keyActionListener = keyActionListener
        }
        candidateLayout.modeBar.onModeClick = ::requestMode
        updateTabs(fcitx.runImmediately { inputPanelCached.tabs })
        candidateTotal = horizontalCandidate.adapter.total
        offsetJob = service.lifecycleScope.launch {
            horizontalCandidate.expandedCandidateOffset.collect {
                if (it <= 0) {
                    windowManager.attachWindow(KeyboardWindow)
                } else {
                    candidateLayout.resetPosition()
                    adapter.refreshWithOffset(0)
                }
            }
        }
        candidatesSubmitJob = service.lifecycleScope.launch {
            candidatesPager.flow.collectLatest {
                adapter.submitData(it)
            }
        }
    }

    fun bindCandidateUiViewHolder(holder: CandidateViewHolder) {
        holder.itemView.setOnClickListener {
            fcitx.launchOnReady { it.select(holder.idx) }
        }
        holder.itemView.setOnLongClickListener {
            inputView.showCandidateActionMenu(holder.idx, holder.candidate.text, holder.ui.root)
            true
        }
    }

    fun recycleCandidateViewHolder(holder: CandidateViewHolder) {
        holder.itemView.setOnClickListener(null)
        holder.itemView.setOnLongClickListener(null)
    }

    override fun onDetached() {
        bar.expandButtonStateMachine.push(
            ExpandedCandidatesDetached,
            ExpandedCandidatesEmpty to (horizontalCandidate.adapter.total == adapter.offset)
        )
        candidatesSubmitJob?.cancel()
        offsetJob?.cancel()
        candidateLayout.embeddedKeyboard.keyActionListener = null
        candidateLayout.modeBar.onModeClick = null
    }

    override fun onPreeditEmptyStateUpdate(empty: Boolean) {
        if (empty) {
            windowManager.attachWindow(KeyboardWindow)
        }
    }

    override fun onCandidateUpdate(data: FcitxEvent.CandidateListEvent.Data) {
        candidateTotal = data.total
        // The paging source is independent from the horizontal candidate adapter. Refresh it
        // explicitly so partially selecting a phrase updates both candidate text and holder idx.
        adapter.refreshWithOffset(adapter.offset)
    }

    override fun onInputPanelUpdate(data: FcitxEvent.InputPanelEvent.Data) {
        updateTabs(data.tabs)
    }

}