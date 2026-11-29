package org.agentej.android.ui

import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.*
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.*
import org.agentej.android.Native
import org.json.JSONObject
import java.util.Locale

private const val MAX_ROWS = 1000
private const val FILTER_MAX = 128
private val SORTS = listOf("rss" to "RSS", "cpu" to "CPU", "pid" to "PID")
private val LIMITS = listOf(100, 300, 1000)

/** One `processes[]` entry of `Native.procList`; sizes are KiB, CPU is milliseconds. */
private data class Proc(
    val pid: Int, val ppid: Int, val uid: Int, val state: String, val stateCode: Int,
    val rssKb: Long, val vszKb: Long, val cpuMs: Long, val name: String, val cmdline: String
)

private data class ProcSnapshot(
    val total: Int, val shown: Int, val sort: String, val limit: Int,
    val truncated: Boolean, val processes: List<Proc>
)

private sealed interface Listing {
    data class Ok(val snapshot: ProcSnapshot) : Listing
    data class Err(val message: String) : Listing
}

private data class PendingKill(val pid: Int, val name: String, val force: Boolean)
/** Handles empty text, "-1<TAB>detail" and malformed JSON in one place. */
private fun objectOf(raw: String?, what: String): Pair<JSONObject?, String?> {
    val text = raw?.trim().orEmpty()
    if (text.isEmpty()) return null to "no data from native core"
    if (text == "-1" || text.startsWith("-1\t")) {
        val detail = text.substringAfter('\t', "").trim().replace('\n', ' ').replace('\r', ' ')
        return null to detail.ifBlank { "$what unavailable" }.take(200)
    }
    return try { JSONObject(text) to null } catch (_: Exception) { null to "malformed $what JSON" }
}

private fun jsonError(o: JSONObject): String = jsonText(o, "error").ifBlank { o.toString() }
private fun jsonText(o: JSONObject, key: String): String =
    o.optString(key, "").let { if (it == "null") "" else it }

private fun parseProc(o: JSONObject?): Proc? {
    if (o == null) return null
    val pid = o.optInt("pid", -1)
    if (pid <= 0) return null
    val state = jsonText(o, "state").ifBlank { "?" }
    return Proc(
        pid, o.optInt("ppid", 0), o.optInt("uid", -1), state,
        o.optInt("state_code", state.first().code),
        o.optLong("rss_kb", 0L).coerceAtLeast(0L), o.optLong("vsz_kb", 0L).coerceAtLeast(0L),
        o.optLong("cpu_ms", 0L).coerceAtLeast(0L), jsonText(o, "name"), jsonText(o, "cmdline")
    )
}

private fun parseList(raw: String?): Listing {
    val (json, parseError) = objectOf(raw, "process list")
    if (json == null) return Listing.Err(parseError ?: "process list unavailable")
    if (json.optInt("status", 1) != 0) return Listing.Err(jsonError(json))
    val array = json.optJSONArray("processes") ?: return Listing.Err("process list JSON has no \"processes\" array")
    val rows = ArrayList<Proc>(minOf(array.length(), MAX_ROWS))
    for (i in 0 until minOf(array.length(), MAX_ROWS)) parseProc(array.optJSONObject(i))?.let(rows::add)
    return Listing.Ok(ProcSnapshot(
        json.optInt("total", rows.size).coerceAtLeast(rows.size), rows.size,
        jsonText(json, "sort").ifBlank { "rss" }, json.optInt("limit", rows.size).coerceIn(1, MAX_ROWS),
        json.optBoolean("truncated", false), rows
    ))
}

private fun parseProcJson(raw: String?): Pair<Proc?, String?> {
    val (json, parseError) = objectOf(raw, "process")
    if (json == null) return null to (parseError ?: "process unavailable")
    if (json.optInt("status", 1) != 0) return null to jsonError(json)
    val proc = parseProc(json)
    return proc to (if (proc == null) "process JSON has no pid" else null)
}

/** null means the signal was delivered; otherwise the native error text, verbatim. */
private fun killFailure(raw: String?): String? {
    if (raw?.trim() == "0") return null
    val (json, parseError) = objectOf(raw, "kill")
    if (json == null) return parseError ?: "kill result unavailable"
    return if (json.optInt("status", 1) != 0) jsonError(json) else null
}

private fun safeNative(call: () -> String): String =
    runCatching(call).getOrElse { "-1\t${it.javaClass.simpleName}: ${it.message ?: "call failed"}" }
private fun fmtMib(kib: Long) = String.format(Locale.US, "%.1f MiB", kib.coerceAtLeast(0L) / 1024.0)
private fun fmtKib(kib: Long) = when {
    kib <= 0L -> "0 KiB"
    kib < 1024L -> "$kib KiB"
    kib < 1024L * 1024L -> String.format(Locale.US, "%.1f MiB", kib / 1024.0)
    else -> String.format(Locale.US, "%.2f GiB", kib / 1048576.0)
}
private fun fmtCpu(ms: Long) = String.format(Locale.US, "%.2f s", ms.coerceAtLeast(0L) / 1000.0)
private fun fmtUid(uid: Int) = if (uid >= 0) uid.toString() else "—"
private fun stateLabel(state: String) = when (state.firstOrNull()) {
    'R' -> "running"; 'S' -> "sleeping"; 'D' -> "disk sleep"; 'Z' -> "zombie"
    'T' -> "stopped"; 't' -> "tracing"; 'X', 'x' -> "dead"; 'I' -> "idle"
    'W' -> "paging"; 'P' -> "parked"; else -> "unknown"
}

@Composable
fun ProcessScreen(onBack: () -> Unit) {
    val scope = rememberCoroutineScope()
    var paused by rememberSaveable { mutableStateOf(false) }
    var sort by rememberSaveable { mutableStateOf("rss") }
    var limit by rememberSaveable { mutableIntStateOf(100) }
    var filterInput by rememberSaveable { mutableStateOf("") }
    var filter by remember { mutableStateOf(filterInput.trim()) }
    var snapshot by remember { mutableStateOf<ProcSnapshot?>(null) }
    var error by remember { mutableStateOf<String?>(null) }
    var reload by remember { mutableIntStateOf(0) }
    var detail by remember { mutableStateOf<Proc?>(null) }
    var detailError by remember { mutableStateOf<String?>(null) }
    var pendingKill by remember { mutableStateOf<PendingKill?>(null) }
    var killError by remember { mutableStateOf<String?>(null) }
    var notice by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(filterInput) { delay(350L); filter = filterInput.trim().take(FILTER_MAX) }

    /* One load per key change — RELOAD works while paused — then the 2 s loop. */
    LaunchedEffect(paused, sort, filter, limit, reload) {
        while (true) {
            val result = withContext(Dispatchers.IO) {
                parseList(safeNative { Native.procList(sort, limit, filter) })
            }
            when (result) {
                is Listing.Ok -> { snapshot = result.snapshot; error = null }
                is Listing.Err -> error = result.message
            }
            if (paused) break
            delay(2_000L)
        }
    }

    LaunchedEffect(detail?.pid) {
        val pid = detail?.pid ?: return@LaunchedEffect
        val (fresh, problem) = withContext(Dispatchers.IO) {
            parseProcJson(safeNative { Native.procInfo(pid) })
        }
        if (detail?.pid == pid) { if (fresh != null) detail = fresh; detailError = problem }
    }

    LaunchedEffect(notice) { if (notice != null) { delay(4_000L); notice = null } }

    fun sendKill(kill: PendingKill) {
        pendingKill = null
        val signal = if (kill.force) 9 else 15
        scope.launch {
            val failure = withContext(Dispatchers.IO) {
                killFailure(safeNative { Native.procKill(kill.pid, signal, kill.force) })
            }
            if (failure != null) killError = failure
            else { notice = "$signal sent to pid ${kill.pid} (${kill.name})"; reload++ }
        }
    }

    val procs = snapshot?.processes.orEmpty()
    val subtitle = when {
        snapshot == null && error == null -> "reading /proc…"
        snapshot == null -> "unavailable"
        paused -> "paused · ${snapshot?.shown ?: 0} shown"
        error != null -> "poll failed · showing last sample"
        else -> "live · every 2 s"
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        EjTopBar(title = "Processes", subtitle = subtitle,
            leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }) {
            TextButton(onClick = { reload++ }) { Text("RELOAD", fontSize = 11.sp) }
            TextButton(onClick = { paused = !paused }) { Text(if (paused) "RESUME" else "PAUSE", fontSize = 11.sp) }
        }
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)

        Row(Modifier.fillMaxWidth().padding(start = 12.dp, end = 12.dp, top = 8.dp),
            verticalAlignment = Alignment.CenterVertically) {
            OutlinedTextField(filterInput, { filterInput = it.take(FILTER_MAX) }, Modifier.weight(1f),
                singleLine = true, label = { Text("Filter name / cmdline", fontSize = 11.sp) },
                textStyle = MaterialTheme.typography.bodySmall.copy(fontSize = 12.sp, fontFamily = FontFamily.Monospace))
            TextButton(onClick = { filterInput = "" }, enabled = filterInput.isNotEmpty()) { Text("CLEAR", fontSize = 10.sp) }
        }

        Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 12.dp),
            horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
            Text("SORT", fontSize = 9.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
            SORTS.forEach { (key, label) -> FilterChip(sort == key, { sort = key }, { Text(label, fontSize = 10.sp) }) }
            Text("LIMIT", fontSize = 9.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
            LIMITS.forEach { n -> FilterChip(limit == n, { limit = n }, { Text("$n", fontSize = 10.sp) }) }
        }

        Surface(color = MaterialTheme.colorScheme.surfaceContainer, shape = RoundedCornerShape(8.dp),
            modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp)) {
            Column(Modifier.padding(horizontal = 12.dp, vertical = 8.dp)) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Text("${snapshot?.total?.toString() ?: "—"} processes · ${snapshot?.shown?.toString() ?: "—"} shown",
                        fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurface, modifier = Modifier.weight(1f))
                    Text("sort ${snapshot?.sort ?: sort} · limit ${snapshot?.limit ?: limit}", fontSize = 10.sp,
                        fontFamily = FontFamily.Monospace, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                if (snapshot?.truncated == true) Text("list truncated at ${snapshot?.limit ?: limit}; raise the limit or narrow the filter",
                    fontSize = 10.sp, color = Ej.colors.warning)
                Text("Android may restrict /proc for other UIDs without root; uid — means /proc/<pid>/status was unreadable.",
                    fontSize = 9.5.sp, lineHeight = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 3.dp))
            }
        }

        if (snapshot != null) error?.let {
            StatusBar("poll failed · $it · showing last sample", MaterialTheme.colorScheme.error)
        }
        notice?.let { StatusBar("kill · $it", Ej.colors.success) }

        when {
            snapshot == null && error != null -> Box(Modifier.weight(1f).fillMaxWidth()) {
                EmptyState("Process list unavailable", "$error\n\nAndroid may not expose /proc for other UIDs without root.")
            }
            snapshot == null -> Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                CircularProgressIndicator()
            }
            procs.isEmpty() -> Box(Modifier.weight(1f).fillMaxWidth()) {
                EmptyState(if (filter.isBlank()) "No processes visible" else "No matching processes",
                    if (filter.isBlank()) "The native core returned an empty list. Android may restrict /proc for other UIDs without root."
                    else "Filter \"$filter\" matched nothing · change it or clear it.")
            }
            else -> LazyColumn(Modifier.weight(1f).fillMaxWidth()) {
                items(procs, key = { it.pid }) { proc -> ProcRow(proc) { detail = proc; detailError = null } }
            }
        }
    }

    detail?.let { proc ->
        AlertDialog(
            onDismissRequest = { detail = null; detailError = null },
            title = { Text("${proc.name.ifBlank { "pid ${proc.pid}" }} · pid ${proc.pid}",
                fontSize = 15.sp, maxLines = 2, overflow = TextOverflow.Ellipsis) },
            text = {
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    FactRow("PID", proc.pid.toString())
                    FactRow("PPID", proc.ppid.toString())
                    FactRow("UID", fmtUid(proc.uid))
                    FactRow("State", "${proc.state} · ${stateLabel(proc.state)} · code ${proc.stateCode}")
                    FactRow("RSS", "${fmtMib(proc.rssKb)} · ${proc.rssKb} KiB")
                    FactRow("VSZ", "${fmtKib(proc.vszKb)} · ${proc.vszKb} KiB")
                    FactRow("CPU time", "${fmtCpu(proc.cpuMs)} · ${proc.cpuMs} ms")
                    FactRow("Name", proc.name.ifBlank { "—" })
                    FactRow("Cmdline", proc.cmdline.ifBlank { "—" })
                    detailError?.let {
                        Text("live read failed · $it", fontSize = 10.sp, lineHeight = 13.sp,
                            color = MaterialTheme.colorScheme.error,
                            modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 6.dp))
                    }
                }
            },
            confirmButton = {
                Row {
                    TextButton(onClick = { detail = null; detailError = null
                        pendingKill = PendingKill(proc.pid, proc.name, force = false)
                    }) { Text("KILL 15", fontSize = 10.sp, color = Ej.colors.warning) }
                    TextButton(onClick = { detail = null; detailError = null
                        pendingKill = PendingKill(proc.pid, proc.name, force = true)
                    }) { Text("FORCE KILL 9", fontSize = 10.sp, color = MaterialTheme.colorScheme.error) }
                    TextButton(onClick = { detail = null; detailError = null }) { Text("CLOSE", fontSize = 10.sp) }
                }
            }
        )
    }

    pendingKill?.let { kill ->
        AlertDialog(
            onDismissRequest = { pendingKill = null },
            title = { Text(if (kill.force) "Force kill ${kill.name}?" else "Kill ${kill.name}?", fontSize = 15.sp) },
            text = {
                Text(if (kill.force)
                        "SIGKILL (9) cannot be caught. pid ${kill.pid} will be terminated immediately; unsaved state is lost."
                    else "SIGTERM (15) asks pid ${kill.pid} to exit. It may catch the signal; use FORCE KILL if it stays.",
                    fontSize = 12.sp, lineHeight = 17.sp)
            },
            confirmButton = {
                TextButton(onClick = { sendKill(kill) }) {
                    Text(if (kill.force) "SEND SIGKILL 9" else "SEND SIGTERM 15", fontSize = 11.sp,
                        color = if (kill.force) MaterialTheme.colorScheme.error else Ej.colors.warning)
                }
            },
            dismissButton = { TextButton(onClick = { pendingKill = null }) { Text("CANCEL", fontSize = 11.sp) } }
        )
    }

    killError?.let { message ->
        AlertDialog(
            onDismissRequest = { killError = null },
            title = { Text("Kill failed", fontSize = 15.sp) },
            text = { Text(message, fontSize = 11.sp, lineHeight = 15.sp,
                fontFamily = FontFamily.Monospace, color = MaterialTheme.colorScheme.error) },
            confirmButton = { TextButton(onClick = { killError = null }) { Text("OK", fontSize = 11.sp) } }
        )
    }
}

@Composable
private fun StatusBar(text: String, color: Color) {
    Text(text, fontSize = 10.sp, lineHeight = 13.sp, color = color, maxLines = 3,
        overflow = TextOverflow.Ellipsis,
        modifier = Modifier.fillMaxWidth().background(color.copy(alpha = 0.10f))
            .padding(horizontal = 12.dp, vertical = 5.dp))
}

@Composable
private fun ProcRow(proc: Proc, onClick: () -> Unit) {
    val dim = MaterialTheme.colorScheme.onSurfaceVariant
    Row(Modifier.fillMaxWidth().clickable(onClick = onClick).padding(horizontal = 12.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text(proc.name.ifBlank { "pid ${proc.pid}" }, fontSize = 12.sp, fontWeight = FontWeight.Medium,
                    color = MaterialTheme.colorScheme.onSurface, maxLines = 1,
                    overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                Text(fmtMib(proc.rssKb), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurface, modifier = Modifier.padding(start = 8.dp))
            }
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text("pid ${proc.pid} · uid ${fmtUid(proc.uid)} · ${proc.state} ${stateLabel(proc.state)}",
                    fontSize = 9.5.sp, fontFamily = FontFamily.Monospace, color = dim,
                    maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                Text(fmtCpu(proc.cpuMs), fontSize = 9.5.sp, fontFamily = FontFamily.Monospace,
                    color = dim, modifier = Modifier.padding(start = 8.dp))
            }
            Text(proc.cmdline.ifBlank { "no cmdline visible" }, fontSize = 9.5.sp,
                fontFamily = FontFamily.Monospace, color = dim, maxLines = 1,
                overflow = TextOverflow.Ellipsis, modifier = Modifier.fillMaxWidth())
        }
    }
}
