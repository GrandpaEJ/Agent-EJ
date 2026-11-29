package org.agentej.android.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.*
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.*
import androidx.compose.ui.graphics.*
import androidx.compose.ui.input.key.*
import androidx.compose.ui.text.*
import androidx.compose.ui.text.font.*
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.*
import kotlinx.coroutines.*
import org.agentej.android.Native
import org.json.JSONObject
import kotlin.concurrent.thread

/*
 * Line console over the native PTY: CSI/OSC/charset escapes are stripped (no SGR
 * colours), no cursor addressing or alternate screen. Fixed 80x24; text is sent
 * on SEND/Enter, special keys immediately. Full-screen apps (vi, top) cannot run.
 */
private const val MAX_LINES = 4_000
private const val MAX_CHARS = 256 * 1024
private const val MAX_LINE = 8 * 1024
private const val MAX_INPUT = 8 * 1024
private const val EXEC_TIMEOUT_MS = 15_000
private const val EXEC_ECHO_MAX = 192 * 1024
/* Root is attempted through the device's su only; the app bundles no root logic.
 * su may show an on-device prompt and has to be granted there. */
private const val ROOT_SHELL = "/system/bin/su"
private const val ROOT_PROBE_MS = 1_500L
private const val ROOT_UNAVAILABLE = "root shell unavailable (no su / denied)"
private val TERM_FG = Color(0xFFD7DAE0)
private val TERM_DIM = Color(0xFF8E949D)
private val TERM_ERROR = Color(0xFFFF7A7A)

private enum class SessionStatus { OPENING, LIVE, EOF, ERROR, ONE_SHOT }
/** [tone]: 0 output, 1 dim system line, 2 error system line. */
private data class TermLine(val id: Long, val text: String, val tone: Int = 0)

/**
 * One PTY behind a monitor: term.h forbids concurrent session use; tokens keep
 * an old read loop off a replacement session. closeAll() is async and token-bound,
 * so it never blocks the UI nor kills a newer session.
 */
private class TermEngine {
    private val lock = Any()
    private var next = 1L
    @Volatile private var active = 0L
    private var fd = 0L

    fun open(command: String?, cols: Int, rows: Int): Long = synchronized(lock) {
        closeLocked()
        track(runCatching { Native.termOpen(command, cols, rows) }.getOrDefault(0L))
    }
    /** Explicit shell ([shell] = /system/bin/su for root); same close-before-open rules. */
    fun openShell(shell: String?, command: String?, cols: Int, rows: Int): Long = synchronized(lock) {
        closeLocked()
        track(runCatching { Native.termOpenShell(shell, command, cols, rows) }.getOrDefault(0L))
    }
    private fun track(h: Long): Long {
        if (h <= 0L) return 0L
        fd = h
        active = next++
        return active
    }
    fun read(token: Long, timeoutMs: Int): ByteArray? = synchronized(lock) {
        if (fd == 0L || token != active) null
        else runCatching { Native.termRead(fd, timeoutMs) }.getOrNull()
    }
    fun write(token: Long, text: String): Int = synchronized(lock) {
        if (fd == 0L || token != active) -1
        else runCatching { Native.termWrite(fd, text) }.getOrDefault(-1)
    }
    fun close(token: Long) { synchronized(lock) { if (token == active) closeLocked() } }
    /** Closes only the session current at call time; a newer session is never killed. */
    fun closeAll() {
        val token = active
        if (token != 0L) thread(isDaemon = true, name = "ej-term-close") { close(token) }
    }
    private fun closeLocked() {
        val h = fd
        fd = 0L
        active = 0L
        if (h != 0L) runCatching { Native.termClose(h) }
    }
}

/**
 * Bounded, UI-thread-only scrollback. A bare CR is held until the next visible
 * byte: "\r\n" is a newline while "10%\r20%" overwrites the line (progress bars).
 * Parser states: 0 normal, 1 ESC, 2 CSI, 3 OSC, 4 OSC-after-ESC, 5 charset.
 */
private class TermBuffer {
    private val done = ArrayDeque<TermLine>()
    private val cur = StringBuilder()
    private var chars = 0
    private var nextId = 1L
    private var id = nextId++
    private var parser = 0
    private var cr = false

    var lines by mutableStateOf<List<TermLine>>(emptyList())
        private set

    fun append(raw: String) { for (c in raw) feed(c); publish() }

    fun clear() {
        done.clear(); cur.setLength(0); chars = 0; id = nextId++
        parser = 0; cr = false; lines = emptyList()
    }

    /** Commits a partial line, then adds a dim/error system line. */
    fun note(text: String, error: Boolean = false) {
        if (cur.isNotEmpty()) { cr = false; commit() }
        val body = if (text.length > 4096) text.take(4096) + "…" else text
        done.addLast(TermLine(nextId++, body, if (error) 2 else 1))
        chars += body.length; trim(); publish()
    }

    private fun feed(c: Char) {
        when (parser) {
            0 -> when (c) {
                '\r' -> cr = true
                '\n' -> { cr = false; commit() }
                '\t' -> { settle(); repeat(8 - cur.length % 8) { emit(' ') } }
                '\b' -> { settle(); if (cur.isNotEmpty()) cur.deleteCharAt(cur.lastIndex) }
                '\u001b' -> parser = 1
                else -> if (c.code >= 0x20 && c.code != 0x7f) { settle(); emit(c) }
            }
            1 -> parser = when (c) {
                '[' -> 2; ']', 'P', 'X', '^', '_' -> 3; '(', ')', '#', '%' -> 5; else -> 0
            }
            2 -> if (c in '@'..'~') parser = 0 // CSI final byte: drop the sequence
            3 -> if (c == '\u0007') parser = 0 else if (c == '\u001b') parser = 4
            4 -> parser = if (c == '\\') 0 else if (c == '\u001b') 4 else 3
            else -> parser = 0
        }
    }

    private fun emit(c: Char) { cur.append(c); if (cur.length >= MAX_LINE) commit() }
    private fun settle() { if (cr) { cr = false; cur.setLength(0) } }
    private fun commit() {
        val line = TermLine(id, cur.toString())
        done.addLast(line); chars += line.text.length; trim()
        id = nextId++; cur.setLength(0)
    }
    private fun trim() {
        while (done.size > MAX_LINES || chars > MAX_CHARS) chars -= done.removeFirst().text.length
    }
    private fun publish() {
        val out = ArrayList<TermLine>(done.size + 1)
        out.addAll(done)
        if (cur.isNotEmpty()) out.add(TermLine(id, cur.toString()))
        lines = out
    }
}

@Composable
fun TerminalScreen(onBack: () -> Unit) {
    val cs = MaterialTheme.colorScheme
    val engine = remember { TermEngine() }
    val buffer = remember { TermBuffer() }
    val scope = rememberCoroutineScope()
    val list = rememberLazyListState()
    val focus = remember { FocusRequester() }
    val lines = buffer.lines
    var font by rememberSaveable { mutableIntStateOf(13) }
    var oneShot by rememberSaveable { mutableStateOf(false) }
    var paused by remember { mutableStateOf(false) }
    var input by rememberSaveable { mutableStateOf("") }
    var status by remember { mutableStateOf(SessionStatus.OPENING) }
    var token by remember { mutableStateOf(0L) }
    var epoch by remember { mutableIntStateOf(0) }
    var busy by remember { mutableStateOf(false) }
    var note by remember { mutableStateOf<String?>(null) }
    /* rootWanted = user asked for su; rootActive = probe proved this PTY is root. */
    var rootWanted by rememberSaveable { mutableStateOf(false) }
    var rootActive by remember { mutableStateOf(false) }
    var rootNotice by remember { mutableStateOf<String?>(null) }
    val history = remember { mutableStateListOf<String>() }
    var histPos by remember { mutableIntStateOf(0) }
    var draft by remember { mutableStateOf("") }
    val pausedNow by rememberUpdatedState(paused)
    val shellLive = !oneShot && status == SessionStatus.LIVE && token != 0L
    val finish: () -> Unit = { engine.closeAll(); onBack() }

    fun failRoot() {
        rootActive = false
        rootWanted = false
        rootNotice = ROOT_UNAVAILABLE
        buffer.note("$ROOT_UNAVAILABLE — using the normal shell", true)
    }

    /**
     * Give the su PTY up to ROOT_PROBE_MS to prove itself: output followed by a
     * live pause, or simply no hang-up. termRead NULL is EOF, so a missing or
     * denied su (message then exit) is caught before the badge claims "root".
     */
    suspend fun probeRoot(t: Long): Boolean {
        val deadline = System.currentTimeMillis() + ROOT_PROBE_MS
        var sawOutput = false
        while (true) {
            val left = deadline - System.currentTimeMillis()
            if (left <= 0L) return true
            val wait = minOf(left, if (sawOutput) 200L else 120L).toInt()
            val bytes = withContext(Dispatchers.IO) { engine.read(t, wait) }
            if (bytes == null) return false
            if (bytes.isNotEmpty()) {
                buffer.append(bytes.toString(Charsets.UTF_8))
                sawOutput = true
            } else if (sawOutput) {
                return true
            }
        }
    }

    fun pushHistory(cmd: String) {
        if (cmd.isNotBlank() && history.lastOrNull() != cmd) history.add(cmd)
        histPos = history.size; draft = ""
    }
    fun historyUp() {
        if (history.isEmpty()) return
        if (histPos >= history.size) { draft = input; histPos = history.size }
        if (histPos > 0) histPos--
        input = history[histPos]; focus.requestFocus()
    }
    fun historyDown() {
        if (history.isEmpty()) return
        if (histPos < history.size - 1) { histPos++; input = history[histPos] }
        else { histPos = history.size; input = draft }
        focus.requestFocus()
    }
    fun sendRaw(raw: String) {
        if (!shellLive) return
        val t = token; note = null
        scope.launch {
            val n = withContext(Dispatchers.IO) { engine.write(t, raw) }
            if (n <= 0) note = "Write failed — the shell may have exited"
            focus.requestFocus()
        }
    }
    fun submit() {
        val cmd = input
        if (cmd.isBlank() || (oneShot && busy)) return
        if (!oneShot && !shellLive) { note = "Shell is not running — STOP restarts it"; return }
        input = ""; pushHistory(cmd); note = null; focus.requestFocus()
        if (!oneShot) {
            val t = token
            scope.launch {
                val n = withContext(Dispatchers.IO) { engine.write(t, cmd + "\n") }
                if (n <= 0) note = "Write failed — the shell may have exited"
                focus.requestFocus()
            }
            return
        }
        busy = true; buffer.note("$ $cmd")
        scope.launch {
            val raw = withContext(Dispatchers.IO) {
                runCatching { JSONObject(Native.termExec(cmd, EXEC_TIMEOUT_MS)) }
            }
            val o = raw.getOrNull()
            busy = false
            if (o == null) buffer.note("termExec failed: ${raw.exceptionOrNull()?.message ?: "bad JSON"}", true)
            else {
                val out = o.optString("output")
                buffer.append(out.take(EXEC_ECHO_MAX))
                if (out.length > EXEC_ECHO_MAX) buffer.note("… output truncated at 192 KiB")
                val err = o.optString("error")
                if (err.isNotEmpty()) buffer.note(err, true)
                val st = o.optInt("status", 0); val code = o.optInt("exit_code", -1)
                buffer.note(if (st != 0) "[engine failure]" else "[exit $code]", st != 0 || code != 0)
            }
            focus.requestFocus()
        }
    }

    /* This effect owns the session; cancellation (STOP, mode flip, ROOT toggle,
     * dispose) closes it. rootWanted is a key so a failed su can fall back by
     * clearing it and letting this effect rerun with the normal shell. */
    LaunchedEffect(oneShot, epoch, rootWanted) {
        token = 0L; note = null; paused = false; rootActive = false
        if (oneShot) {
            withContext(Dispatchers.IO) { engine.closeAll() }
            status = SessionStatus.ONE_SHOT
            return@LaunchedEffect
        }
        val wantRoot = rootWanted
        status = SessionStatus.OPENING
        /* NonCancellable: if dispose lands mid-open, we still get the handle and close it below. */
        val t = withContext(NonCancellable + Dispatchers.IO) {
            if (wantRoot) engine.openShell(ROOT_SHELL, null, 80, 24)
            else engine.open(null, 80, 24)
        }
        if (!isActive) { withContext(NonCancellable + Dispatchers.IO) { engine.close(t) }; return@LaunchedEffect }
        if (t == 0L) {
            if (wantRoot) failRoot()
            else { status = SessionStatus.ERROR; note = "Could not open a PTY shell" }
            return@LaunchedEffect
        }
        token = t
        try {
            if (wantRoot) {
                if (!probeRoot(t)) {
                    token = 0L
                    failRoot() // clears rootWanted: normal shell is opened by the rerun
                    return@LaunchedEffect
                }
                rootActive = true; rootNotice = null
            }
            status = SessionStatus.LIVE
            while (isActive) {
                if (pausedNow) { delay(80); continue }
                val bytes = withContext(Dispatchers.IO) { engine.read(t, 120) }
                when {
                    bytes == null -> {
                        if (isActive && token == t) status = SessionStatus.EOF
                        break
                    }
                    bytes.isEmpty() -> delay(60) // termRead timeout; keep polling
                    else -> buffer.append(bytes.toString(Charsets.UTF_8))
                }
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            if (token == t) { status = SessionStatus.ERROR; note = e.message ?: e.javaClass.simpleName }
        } finally {
            withContext(NonCancellable + Dispatchers.IO) { engine.close(t) }
            if (token == t) token = 0L
        }
    }

    DisposableEffect(Unit) { onDispose { engine.closeAll() } }
    BackHandler { finish() }
    LaunchedEffect(Unit) { focus.requestFocus() }

    val followTail by remember {
        derivedStateOf {
            val info = list.layoutInfo
            info.totalItemsCount == 0 || (info.visibleItemsInfo.lastOrNull()?.index ?: -1) >= info.totalItemsCount - 2
        }
    }
    LaunchedEffect(lines.lastOrNull()?.id, lines.lastOrNull()?.text?.length, font) {
        if (followTail && lines.isNotEmpty()) list.scrollToItem(lines.lastIndex)
    }

    Column(Modifier.fillMaxSize().background(cs.background).safeDrawingPadding()) {
        EjTopBar(
            title = "Terminal",
            subtitle = if (oneShot) "exec · one-shot commands" else
                (if (rootActive) "root · " else "shell · ") + when (status) {
                    SessionStatus.OPENING -> "starting"
                    SessionStatus.LIVE -> if (paused) "paused · 80×24" else "live · 80×24"
                    SessionStatus.EOF -> "ended"
                    SessionStatus.ERROR -> "failed"
                    else -> "80×24"
                },
            leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back") { finish() } }
        )
        HorizontalDivider(color = cs.outlineVariant)
        Row(
            Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 8.dp, vertical = 2.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(2.dp)
        ) {
            val badge = if (oneShot) Ej.colors.warning else Ej.colors.success
            Text(
                if (oneShot) "exec" else if (rootActive) "root" else "shell",
                fontSize = 10.sp, fontFamily = FontFamily.Monospace, color = badge,
                modifier = Modifier.background(badge.copy(alpha = 0.14f), RoundedCornerShape(4.dp)).padding(horizontal = 6.dp, vertical = 3.dp)
            )
            Spacer(Modifier.width(4.dp))
            ToolLabel("CLEAR") { buffer.clear(); note = null; rootNotice = null }
            ToolLabel("STOP", enabled = !oneShot) { epoch++ }
            ToolLabel(if (rootWanted) "✓ ROOT" else "○ ROOT", enabled = !oneShot,
                tint = if (rootWanted) Ej.colors.warning else cs.onSurfaceVariant) {
                rootWanted = !rootWanted; rootActive = false; rootNotice = null; note = null
            }
            ToolLabel("A−", enabled = font > 12) { font-- }
            Text("${font}sp", fontSize = 10.sp, color = cs.onSurfaceVariant, modifier = Modifier.padding(horizontal = 3.dp))
            ToolLabel("A+", enabled = font < 20) { font++ }
            ToolLabel(if (paused) "RESUME" else "PAUSE", enabled = shellLive) { paused = !paused }
            ToolLabel(if (oneShot) "✓ ONE-SHOT" else "○ ONE-SHOT", enabled = !busy,
                tint = if (oneShot) Ej.colors.warning else cs.onSurfaceVariant) { oneShot = !oneShot; note = null }
        }

        val banner = when {
            status == SessionStatus.ERROR -> (note ?: "Terminal unavailable") to cs.error
            status == SessionStatus.EOF -> "Shell exited — STOP opens a new session." to cs.onSurfaceVariant
            else -> (note ?: rootNotice)?.let { it to Ej.colors.warning }
        }
        banner?.let { (text, color) ->
            Text(text, fontSize = 10.sp, lineHeight = 14.sp, color = color,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 3.dp))
        }
        if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())

        Box(Modifier.weight(1f).fillMaxWidth().padding(horizontal = 8.dp)
            .clip(RoundedCornerShape(8.dp)).background(cs.surfaceContainerLowest)) {
            if (lines.isEmpty()) Text(
                when {
                    oneShot -> "One-shot mode.\nEach command runs with termExec on a fresh PTY.\nFull-screen interactive apps are not supported."
                    status == SessionStatus.OPENING ->
                        if (rootWanted) "Opening root shell (/system/bin/su)…" else "Opening /system/bin/sh on a PTY…"
                    status == SessionStatus.ERROR -> note ?: "The PTY could not be opened."
                    status == SessionStatus.EOF -> "The shell exited.\nTap STOP for a new session."
                    else -> "Waiting for output…"
                },
                fontSize = 12.sp, lineHeight = 18.sp, color = cs.onSurfaceVariant,
                modifier = Modifier.align(Alignment.Center).padding(24.dp)
            ) else LazyColumn(
                state = list,
                modifier = Modifier.fillMaxSize(),
                contentPadding = PaddingValues(horizontal = 10.dp, vertical = 8.dp)
            ) {
                items(lines, key = { it.id }) { line ->
                    Text(if (line.text.isEmpty()) " " else line.text, fontFamily = FontFamily.Monospace,
                        fontSize = font.sp, lineHeight = (font * 1.35f).sp,
                        color = when (line.tone) { 1 -> TERM_DIM; 2 -> TERM_ERROR; else -> TERM_FG },
                        modifier = Modifier.fillMaxWidth())
                }
            }
        }

        Text(
            "Line console · full-screen apps (vi, htop) are not supported" +
                if (!oneShot && rootWanted) " · root uses su (it may prompt on-device)" else "",
            fontSize = 9.5.sp, color = cs.onSurfaceVariant,
            modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 3.dp)
        )
        Row(Modifier.fillMaxWidth().padding(horizontal = 10.dp), verticalAlignment = Alignment.CenterVertically) {
            ToolLabel("TAB", enabled = shellLive) { sendRaw("\t") }
            ToolLabel("CTRL-C", enabled = shellLive) { input = ""; sendRaw("\u0003") }
            ToolLabel("CTRL-D", enabled = shellLive) { sendRaw("\u0004") }
            Spacer(Modifier.weight(1f))
            IconBtn(Icons.Default.KeyboardArrowUp, "Older command", enabled = history.isNotEmpty()) { historyUp() }
            IconBtn(Icons.Default.KeyboardArrowDown, "Newer command", enabled = history.isNotEmpty()) { historyDown() }
        }
        HorizontalDivider(color = cs.outlineVariant)
        Row(Modifier.fillMaxWidth().padding(start = 12.dp, end = 8.dp, top = 2.dp, bottom = 6.dp),
            verticalAlignment = Alignment.CenterVertically) {
            Text(if (oneShot) "›" else "$", fontFamily = FontFamily.Monospace, fontSize = font.sp, color = cs.primary)
            BasicTextField(
                value = input,
                onValueChange = { input = it.take(MAX_INPUT) },
                modifier = Modifier.weight(1f).padding(horizontal = 8.dp).focusRequester(focus)
                    .onPreviewKeyEvent { ev ->
                        if (ev.type != KeyEventType.KeyDown) false
                        else when (ev.key) {
                            Key.Enter -> { submit(); true }
                            Key.DirectionUp -> { historyUp(); true }
                            Key.DirectionDown -> { historyDown(); true }
                            Key.Tab -> { sendRaw("\t"); true }
                            else -> false
                        }
                    },
                textStyle = TextStyle(color = cs.onSurface, fontFamily = FontFamily.Monospace, fontSize = font.sp),
                singleLine = true, cursorBrush = SolidColor(cs.primary),
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
                keyboardActions = KeyboardActions(onSend = { submit() })
            )
            Button(onClick = { submit() }, enabled = input.isNotBlank() && !busy && (oneShot || shellLive),
                contentPadding = PaddingValues(horizontal = 14.dp, vertical = 8.dp)) {
                Text(if (oneShot) "RUN" else "SEND", fontSize = 11.sp)
            }
        }
    }
}

@Composable
private fun ToolLabel(text: String, enabled: Boolean = true,
    tint: Color? = null, onClick: () -> Unit) {
    val base = tint ?: MaterialTheme.colorScheme.onSurface
    Text(text, fontSize = 11.sp, fontWeight = FontWeight.Medium, maxLines = 1,
        color = if (enabled) base else base.copy(alpha = 0.35f),
        modifier = Modifier.clip(RoundedCornerShape(4.dp)).clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 8.dp, vertical = 8.dp))
}
