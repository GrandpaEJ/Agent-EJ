package org.agentej.android.ui

import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshots.SnapshotStateList
import java.util.concurrent.atomic.AtomicLong

/** One open folder in a tab's history; [id] keys its saved scroll state. */
class PaneEntry(val id: Long, val state: BrowserState)

/**
 * One tab of a pane, with its own back/forward history, like a window tab in MT.
 * [id] stays stable for the tab strip; each history entry keeps its own
 * [PaneEntry.id], so switching tabs restores that tab's listing and scroll.
 */
@Stable
class PaneTab(
    val id: Long,
    val stack: MutableList<PaneEntry>,
    val fwd: MutableList<PaneEntry>
) {
    val current: PaneEntry get() = stack.last()
    val st: BrowserState get() = current.state
    val path: String get() = st.path
    val canBack: Boolean get() = stack.size > 1
    val canForward: Boolean get() = fwd.isNotEmpty()

    /** Set by [Pane]; keeps new history ids in the pane's global sequence. */
    internal var nextEntryId: (() -> Long)? = null
    internal var onDropped: (Long) -> Unit = {}

    fun open(path: String) {
        if (path == this.path) { st.reload++; return }
        fwd.forEach { onDropped(it.id) }
        fwd.clear()
        stack.add(PaneEntry(newEntryId(), BrowserState(path)))
    }

    fun back(): Boolean {
        if (stack.size <= 1) return false
        fwd.add(stack.removeAt(stack.lastIndex))
        return true
    }

    fun forward() {
        if (fwd.isNotEmpty()) stack.add(fwd.removeAt(fwd.lastIndex))
    }

    fun reload() { st.reload++ }

    private fun newEntryId(): Long = nextEntryId?.invoke() ?: fallbackIds.incrementAndGet()

    private companion object {
        /** Only used when a [PaneTab] is created outside a [Pane] (tests/previews). */
        val fallbackIds = AtomicLong(Long.MIN_VALUE)
    }
}

/**
 * One file pane with MT-style tabs. Every tab owns a complete back/forward
 * history and its [BrowserState]s; the pane just delegates to the active tab.
 * This keeps the old single-tab call sites (`pane.st`, `pane.open`, …) working.
 */
@Stable
class Pane(start: String, private val nextId: () -> Long) {
    val tabs: SnapshotStateList<PaneTab> = mutableStateListOf(createTab(start))
    var active by mutableIntStateOf(0)
        private set

    val current: PaneEntry get() = tabs[active].current
    val st: BrowserState get() = tabs[active].st
    val path: String get() = tabs[active].path
    val canBack get() = tabs[active].canBack
    val canForward get() = tabs[active].canForward

    /** Kept for source compatibility: the active tab's history. */
    val stack: MutableList<PaneEntry> get() = tabs[active].stack

    /** Ids dropped from a tab or its history, so the caller can forget their saved UI state. */
    var dropped: (Long) -> Unit = {}

    fun open(path: String) { tabs[active].open(path) }

    fun back(): Boolean = tabs[active].back()

    fun forward() { tabs[active].forward() }

    fun reload() { tabs[active].reload() }

    /** Adds a tab at [path], selects it, and returns its index. */
    fun newTab(path: String): Int {
        tabs.add(createTab(path))
        active = tabs.lastIndex
        return active
    }

    /**
     * Closes [index], dropping every saved-state id it owned. The last tab is
     * never closed (the close button is hidden), so a pane always has a tab.
     */
    fun closeTab(index: Int): Boolean {
        if (tabs.size <= 1 || index !in tabs.indices) return false
        val gone = tabs.removeAt(index)
        (gone.stack.asSequence() + gone.fwd.asSequence()).forEach { dropped(it.id) }
        active = when {
            index < active -> active - 1
            active >= tabs.size -> tabs.lastIndex
            else -> active // removed the active tab: the next one slides in
        }
        return true
    }

    fun selectTab(index: Int) {
        if (index in tabs.indices) active = index
    }

    private fun createTab(start: String): PaneTab {
        val tab = PaneTab(
            id = nextId(),
            stack = mutableStateListOf(PaneEntry(nextId(), BrowserState(start))),
            fwd = mutableStateListOf()
        )
        tab.nextEntryId = nextId
        tab.onDropped = { dropped(it) }
        return tab
    }
}
