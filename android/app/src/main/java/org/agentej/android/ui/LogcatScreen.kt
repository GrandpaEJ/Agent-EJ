package org.agentej.android.ui

import android.os.SystemClock
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.External
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference

private const val MAX_LINES = 5000
private const val MAX_RAW = 2048
private val LEVELS = listOf('V', 'D', 'I', 'W', 'E', 'F')
private val THREADTIME = Regex(
    """^(\d{2}-\d{2})\s+(\d{2}:\d{2}:\d{2}\.\d{3})\s+(\d+)\s+(\d+)\s+([VDIWEFAS])\s+(.*?)\s*:\s?(.*)$"""
)

private data class LogLine(
    val id: Long, val time: String, val pid: String, val tid: String,
    val level: Char, val tag: String, val message: String, val raw: String
)

private fun parseLine(id: Long, raw: String): LogLine {
    val g = THREADTIME.find(raw)?.groupValues ?: return LogLine(id, "", "", "", '?', "", raw, raw)
    return LogLine(id, "${g[1]} ${g[2]}", g[3], g[4], g[5][0], g[6].trim(), g[7], raw)
}

private fun severity(level: Char): Int = "VDIWEFAS".indexOf(level).coerceIn(0, 5)

/** 5000-line ring shared by the reader and Compose; paused drops lines instead of queueing them. */
private class LogBuffer {
    private val ring = ArrayDeque<LogLine>()
    private var nextId = 0L
    private var dirty = false

    @Volatile var paused = false

    var lines by mutableStateOf<List<LogLine>>(emptyList())
        private set

    @Synchronized fun add(raw: String) {
        if (paused) return
        ring.addLast(parseLine(nextId++, if (raw.length > MAX_RAW) raw.take(MAX_RAW) + "…" else raw))
        while (ring.size > MAX_LINES) ring.removeFirst()
        dirty = true
    }

    @Synchronized fun isEmpty() = ring.isEmpty()

    @Synchronized fun snapshot() = ArrayList(ring)

    fun publish() {
        val next = synchronized(this) {
            if (!dirty) return
            dirty = false
            ArrayList(ring)
        }
        lines = next
    }

    @Synchronized fun clear() {
        ring.clear()
        dirty = false
        lines = emptyList()
    }
}

@Composable
fun LogcatScreen(onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val mono = TextStyle(
        fontFamily = FontFamily.Monospace, fontSize = 12.sp,
        color = MaterialTheme.colorScheme.onSurface
    )
    val buffer = remember { LogBuffer() }
    val lines = buffer.lines
    val listState = rememberLazyListState()
    val process = remember { AtomicReference<Process?>(null) }
    val disposed = remember { AtomicBoolean(false) }
    var paused by remember { mutableStateOf(false) }
    var query by remember { mutableStateOf("") }
    var minLevel by remember { mutableStateOf('V') }
    var pidText by remember { mutableStateOf("") }
    var failure by remember { mutableStateOf<String?>(null) }
    var note by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(paused) { buffer.paused = paused }

    DisposableEffect(Unit) {
        onDispose {
            buffer.paused = true
            disposed.set(true)
            process.getAndSet(null)?.let { runCatching { it.destroyForcibly() } }
        }
    }

    LaunchedEffect(Unit) {
        val proc = withContext(Dispatchers.IO) {
            runCatching {
                ProcessBuilder("/system/bin/logcat", "-v", "threadtime").start().also { p ->
                    process.set(p)
                    if (disposed.get()) p.destroyForcibly()
                }
            }
        }.getOrElse {
            failure = "Could not start logcat: ${it.message ?: it.javaClass.simpleName}"
            return@LaunchedEffect
        }
        if (disposed.get()) {
            runCatching { proc.destroyForcibly() }
            process.compareAndSet(proc, null)
            return@LaunchedEffect
        }
        val stderr = StringBuilder()
        val errJob = launch(Dispatchers.IO) {
            runCatching {
                proc.errorStream.bufferedReader().forEachLine {
                    if (stderr.length < 4000) stderr.appendLine(it)
                }
            }
        }
        try {
            withContext(Dispatchers.IO) {
                val reader = proc.inputStream.bufferedReader()
                var lastPublish = 0L
                while (true) {
                    val raw = reader.readLine() ?: break
                    buffer.add(raw)
                    val now = SystemClock.elapsedRealtime()
                    if (now - lastPublish >= 120L) {
                        lastPublish = now
                        withContext(Dispatchers.Main.immediate) { buffer.publish() }
                    }
                }
            }
            buffer.publish()
            val code = withContext(Dispatchers.IO) { proc.waitFor() }
            errJob.join()
            if (code != 0 || buffer.isEmpty()) {
                val detail = stderr.toString().trim()
                failure = "logcat exited (code $code)" +
                    (if (detail.isEmpty()) "" else ": ${detail.take(600)}")
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            if (!disposed.get()) failure = "logcat read failed: ${e.message ?: e.javaClass.simpleName}"
        } finally {
            runCatching { proc.destroyForcibly() }
            process.compareAndSet(proc, null)
        }
    }

    val needle = query.trim()
    val wantedPid = pidText.trim()
    val minRank = severity(minLevel)
    val visible = remember(lines, needle, minRank, wantedPid) {
        lines.filter {
            severity(it.level) >= minRank &&
                (wantedPid.isEmpty() || it.pid == wantedPid) &&
                (needle.isEmpty() || it.raw.contains(needle, ignoreCase = true))
        }
    }

    val followTail by remember {
        derivedStateOf {
            val info = listState.layoutInfo
            val last = info.visibleItemsInfo.lastOrNull()?.index ?: -1
            info.totalItemsCount == 0 || last >= info.totalItemsCount - 2
        }
    }
    val stick = followTail
    LaunchedEffect(visible.lastOrNull()?.id, needle, minRank, wantedPid) {
        if (stick && visible.isNotEmpty()) listState.scrollToItem(visible.lastIndex)
    }

    val save: () -> Unit = {
        scope.launch {
            val snapshot = buffer.snapshot()
            if (snapshot.isEmpty()) { note = "Nothing to save"; return@launch }
            val file = withContext(Dispatchers.IO) {
                runCatching {
                    val dir = File(context.cacheDir, "logcat").apply { mkdirs() }
                    val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
                    File(dir, "logcat-$stamp.txt").apply {
                        writeText(snapshot.joinToString("\n") { it.raw })
                    }
                }.getOrNull()
            }
            if (file == null) { note = "Could not write the log to app cache"; return@launch }
            val problem = try {
                External.share(context, file.absolutePath)
            } catch (e: Exception) {
                e.message ?: e.javaClass.simpleName
            }
            note = if (problem == null) "Saved ${snapshot.size} lines · ${file.absolutePath}"
            else "$problem · saved at ${file.absolutePath}"
        }
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        EjTopBar(
            title = "Logcat",
            subtitle = "${lines.size} lines · ${
                if (paused) "paused, new lines dropped" else if (failure != null) "stopped" else "live"
            }",
            leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
        ) {
            TextButton(onClick = { paused = !paused }) { Text(if (paused) "RESUME" else "PAUSE", fontSize = 11.sp) }
            IconBtn(EjIcons.Save, "Save log", enabled = lines.isNotEmpty(), onClick = save)
            IconBtn(Icons.Default.Delete, "Clear log", enabled = lines.isNotEmpty()) {
                buffer.clear()
                note = null
            }
        }
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)

        Row(
            Modifier.fillMaxWidth().padding(start = 12.dp, end = 12.dp, top = 6.dp, bottom = 6.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            OutlinedTextField(
                query, { query = it }, Modifier.weight(1f), singleLine = true,
                textStyle = mono, label = { Text("Filter", fontSize = 12.sp) }
            )
            OutlinedTextField(
                pidText, { new -> pidText = new.filter { it.isDigit() } },
                Modifier.width(96.dp).padding(start = 8.dp), singleLine = true,
                textStyle = mono, label = { Text("PID", fontSize = 11.sp) }
            )
        }

        Row(
            Modifier.fillMaxWidth().padding(horizontal = 12.dp),
            horizontalArrangement = Arrangement.spacedBy(4.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            LEVELS.forEach { level ->
                FilterChip(minLevel == level, { minLevel = level }, { Text("$level", fontSize = 11.sp) })
            }
        }
        Text(
            "Android 13+ may restrict logcat to this app's own logs; command stderr is shown on failure.",
            fontSize = 9.5.sp, lineHeight = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
            maxLines = 2, overflow = TextOverflow.Ellipsis,
            modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 2.dp)
        )
        note?.let { BarNote(it, MaterialTheme.colorScheme.onSurfaceVariant) }
        if (lines.isNotEmpty()) failure?.let { BarNote(it, MaterialTheme.colorScheme.error) }

        val empty = when {
            lines.isEmpty() && failure != null -> "Logcat unavailable" to "$failure\n\nAndroid 13+ blocks most non-own-app logs; the command's stderr is included in this error."
            lines.isEmpty() -> "Waiting for logcat…" to "No buffered lines yet. If the command cannot read logs, its stderr appears here."
            visible.isEmpty() -> "No matching lines" to "Change the text, level or PID filter · ${lines.size} buffered."
            else -> null
        }
        if (empty != null) EmptyState(empty.first, empty.second, Modifier.weight(1f).fillMaxWidth())
        else LazyColumn(state = listState, modifier = Modifier.weight(1f).fillMaxWidth()) {
            items(visible, key = { it.id }) { LogRow(it) }
        }
    }
}

@Composable
private fun BarNote(text: String, color: Color) {
    Text(
        text, fontSize = 10.sp, lineHeight = 13.sp, color = color, maxLines = 3,
        overflow = TextOverflow.Ellipsis,
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 3.dp)
    )
}

@Composable
private fun LogRow(line: LogLine) {
    val dim = MaterialTheme.colorScheme.onSurfaceVariant
    val level = levelColor(line.level)
    Text(
        buildAnnotatedString {
            if (line.level == '?') {
                withStyle(SpanStyle(color = dim)) { append(line.raw) }
            } else {
                withStyle(SpanStyle(color = dim)) {
                    append("${line.time} ${line.pid.padStart(5)} ${line.tid.padStart(5)} ")
                }
                withStyle(SpanStyle(color = level)) { append("${line.level} ${line.tag}") }
                withStyle(SpanStyle(color = dim)) { append(": ") }
                append(line.message)
            }
        },
        fontFamily = FontFamily.Monospace, fontSize = 10.sp, lineHeight = 14.sp,
        color = MaterialTheme.colorScheme.onSurface,
        modifier = Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 1.dp)
    )
}

@Composable
private fun levelColor(level: Char): Color = when (level) {
    'W' -> Ej.colors.warning
    'E', 'F', 'A' -> MaterialTheme.colorScheme.error
    'I' -> Ej.colors.success
    'D' -> MaterialTheme.colorScheme.primary
    'V' -> MaterialTheme.colorScheme.onSurfaceVariant
    else -> MaterialTheme.colorScheme.onSurface
}
