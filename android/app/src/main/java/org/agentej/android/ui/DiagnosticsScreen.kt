package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.json.JSONObject
import java.util.Locale

/** One `Native.metricsRead()` line: /proc counters for this app process only. */
private data class Metrics(
    val pid: Int,
    val threads: Int,
    val rssKb: Long,
    val peakRssKb: Long,
    val vmKb: Long,
    val cpuUserMs: Long,
    val cpuSysMs: Long,
    val wallMs: Long
) {
    val cpuTotalMs: Long get() = cpuUserMs + cpuSysMs
}

/** One `Native.sysinfoRead()` line: device-wide /proc counters; cpu times are cumulative. */
private data class SysInfo(
    val memTotalKb: Long,
    val memAvailableKb: Long,
    val swapTotalKb: Long,
    val swapFreeKb: Long,
    val load1: Double,
    val load5: Double,
    val load15: Double,
    val uptimeS: Long,
    val ncpu: Int,
    val cpuBusyMs: Long,
    val cpuTotalMs: Long
) {
    val memUsedKb: Long get() = (memTotalKb - memAvailableKb).coerceAtLeast(0L)
    val swapUsedKb: Long get() = (swapTotalKb - swapFreeKb).coerceAtLeast(0L)
}

private sealed class Reading {
    data class Ok(val metrics: Metrics) : Reading()
    data class Err(val message: String) : Reading()
}

private sealed class SysReading {
    data class Ok(val sys: SysInfo) : SysReading()
    data class Err(val message: String) : SysReading()
}

/** Handles empty text, "-1<TAB>detail" and malformed JSON in one place. */
private fun objectOf(raw: String?, what: String): Pair<JSONObject?, String?> {
    val text = raw?.trim().orEmpty()
    if (text.isEmpty()) return null to "no data from native core"
    if (text == "-1" || text.startsWith("-1\t")) {
        val detail = text.substringAfter('\t', "").trim()
            .replace('\n', ' ').replace('\r', ' ')
        return null to detail.ifBlank { "$what unavailable" }.take(160)
    }
    return try {
        JSONObject(text) to null
    } catch (_: Exception) {
        null to "malformed $what JSON"
    }
}

private fun parseMetrics(raw: String?): Reading {
    val (json, err) = objectOf(raw, "metrics")
    if (json == null) return Reading.Err(err ?: "metrics unavailable")
    return Reading.Ok(
        Metrics(
            pid = json.optInt("pid", -1),
            threads = json.optInt("threads", 0).coerceAtLeast(0),
            rssKb = json.optLong("rss_kb", 0L).coerceAtLeast(0L),
            peakRssKb = json.optLong("peak_rss_kb", 0L).coerceAtLeast(0L),
            vmKb = json.optLong("vm_kb", 0L).coerceAtLeast(0L),
            cpuUserMs = json.optLong("cpu_user_ms", 0L).coerceAtLeast(0L),
            cpuSysMs = json.optLong("cpu_sys_ms", 0L).coerceAtLeast(0L),
            wallMs = json.optLong("wall_ms", 0L).coerceAtLeast(0L)
        )
    )
}

private fun parseSysInfo(raw: String?): SysReading {
    val (json, err) = objectOf(raw, "sysinfo")
    if (json == null) return SysReading.Err(err ?: "sysinfo unavailable")
    val cpu = json.optJSONObject("cpu")
    return SysReading.Ok(
        SysInfo(
            memTotalKb = json.optLong("mem_total_kb", 0L).coerceAtLeast(0L),
            memAvailableKb = json.optLong("mem_available_kb", 0L).coerceAtLeast(0L),
            swapTotalKb = json.optLong("swap_total_kb", 0L).coerceAtLeast(0L),
            swapFreeKb = json.optLong("swap_free_kb", 0L).coerceAtLeast(0L),
            load1 = finiteLoad(json.optDouble("load1", 0.0)),
            load5 = finiteLoad(json.optDouble("load5", 0.0)),
            load15 = finiteLoad(json.optDouble("load15", 0.0)),
            uptimeS = json.optLong("uptime_s", 0L).coerceAtLeast(0L),
            ncpu = json.optInt("ncpu", 0).coerceAtLeast(0),
            cpuBusyMs = cpu?.optLong("busy_ms", 0L)?.coerceAtLeast(0L) ?: 0L,
            cpuTotalMs = cpu?.optLong("total_ms", 0L)?.coerceAtLeast(0L) ?: 0L
        )
    )
}

private fun finiteLoad(v: Double): Double = if (v.isFinite() && v >= 0.0) v else 0.0

/** /proc reports KiB: keep KiB under 1 MiB, then MiB/GiB. */
private fun fmtKib(kib: Long): String = when {
    kib <= 0L -> "—"
    kib < 1024L -> String.format(Locale.US, "%d KiB", kib)
    kib < 1024L * 1024L -> String.format(Locale.US, "%.1f MiB", kib / 1024.0)
    else -> String.format(Locale.US, "%.2f GiB", kib / 1048576.0)
}

/** A valid zero (e.g. swap used) is not the same as an unavailable counter. */
private fun fmtKibCount(kib: Long): String = if (kib <= 0L) "0 KiB" else fmtKib(kib)

private fun fmtMs(ms: Long): String =
    if (ms < 1000L) "$ms ms" else String.format(Locale.US, "%.2f s", ms / 1000.0)

private fun fmtLoad(v: Double): String = String.format(Locale.US, "%.1f", v)

/** Device uptime in seconds, humanized down to the minute below a day. */
private fun fmtUptime(s: Long): String = when {
    s <= 0L -> "—"
    s >= 86_400L -> String.format(Locale.US, "%d d %02d h", s / 86_400L, (s % 86_400L) / 3_600L)
    s >= 3_600L -> String.format(Locale.US, "%d h %02d m", s / 3_600L, (s % 3_600L) / 60L)
    s >= 60L -> String.format(Locale.US, "%d m %02d s", s / 60L, s % 60L)
    else -> "$s s"
}

/** CLOCK_MONOTONIC (since boot) sample position; a clock label, not a date. */
private fun fmtWall(ms: Long): String = when {
    ms < 60_000L -> String.format(Locale.US, "%.1f s", ms / 1000.0)
    ms < 3_600_000L -> String.format(Locale.US, "%d m %02d s", ms / 60_000L, (ms % 60_000L) / 1000L)
    else -> String.format(Locale.US, "%d h %02d m", ms / 3_600_000L, (ms % 3_600_000L) / 60_000L)
}

/** Δ(user+sys) / Δ(wall) since the screen opened, in percent of one core. */
private fun cpuPercent(baseline: Metrics?, latest: Metrics): Double? {
    val base = baseline ?: return null
    val dw = latest.wallMs - base.wallMs
    val dc = latest.cpuTotalMs - base.cpuTotalMs
    if (dw <= 0L || dc < 0L) return null
    return (dc.toDouble() / dw.toDouble() * 100.0).coerceIn(0.0, 999.0)
}

/** Instantaneous device CPU from the last two successful sysinfo samples. */
private fun cpuDelta(prev: SysInfo?, now: SysInfo): Double? {
    val p = prev ?: return null
    val dt = now.cpuTotalMs - p.cpuTotalMs
    val db = now.cpuBusyMs - p.cpuBusyMs
    if (dt <= 0L || db < 0L) return null
    return (db.toDouble() / dt.toDouble() * 100.0).coerceIn(0.0, 100.0)
}

private fun processDetail(m: Metrics): String =
    (if (m.pid >= 0) "PID ${m.pid}" else "PID —") + " · " + when {
        m.threads <= 0 -> "threads —"
        m.threads == 1 -> "1 thread"
        else -> "${m.threads} threads"
    }

/** JNI poll that never throws: a missing symbol or bad call becomes "-1<TAB>detail". */
private fun safeNative(call: () -> String): String =
    runCatching(call).getOrElse { "-1\t${it.javaClass.simpleName}: ${it.message ?: "call failed"}" }

/** Live process and device counters; the two sources are sampled and kept independently. */
@Composable
fun DiagnosticsScreen(onBack: () -> Unit) {
    var metrics by remember { mutableStateOf<Metrics?>(null) }
    var baseline by remember { mutableStateOf<Metrics?>(null) }
    var processError by remember { mutableStateOf<String?>(null) }
    var sysinfo by remember { mutableStateOf<SysInfo?>(null) }
    var sysPrev by remember { mutableStateOf<SysInfo?>(null) }
    var devicePct by remember { mutableStateOf<Double?>(null) }
    var deviceError by remember { mutableStateOf<String?>(null) }
    var emptyPolls by remember { mutableIntStateOf(0) }
    var paused by remember { mutableStateOf(false) }

    /* Pause cancels the loop; clearing sysPrev makes the first sample after Resume
     * the new baseline, so the paused gap never lands in the CPU delta. */
    LaunchedEffect(paused) {
        if (paused) {
            sysPrev = null
            devicePct = null
            return@LaunchedEffect
        }
        while (true) {
            val (rawMetrics, rawSys) = withContext(Dispatchers.IO) {
                safeNative { Native.metricsRead() } to safeNative { Native.sysinfoRead() }
            }
            when (val r = parseMetrics(rawMetrics)) {
                is Reading.Ok -> {
                    if (baseline == null) baseline = r.metrics
                    metrics = r.metrics
                    processError = null
                }
                is Reading.Err -> processError = r.message
            }
            when (val d = parseSysInfo(rawSys)) {
                is SysReading.Ok -> {
                    val s = d.sys
                    devicePct = cpuDelta(sysPrev, s)
                    if (s.cpuTotalMs > 0L) sysPrev = s
                    sysinfo = s
                    deviceError = null
                }
                is SysReading.Err -> deviceError = d.message
            }
            emptyPolls = if (processError != null && deviceError != null) emptyPolls + 1 else 0
            delay(1000L)
        }
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        EjTopBar(
            title = "Diagnostics",
            subtitle = if (paused) "Process resources · paused" else "Process resources · live",
            leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
        ) {
            TextButton(onClick = { paused = !paused }) {
                Text(if (paused) "RESUME" else "PAUSE", fontSize = 12.sp)
            }
        }
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)

        val m = metrics
        val s = sysinfo
        processError?.let { PollError("process · $it", stale = m != null) }
        deviceError?.let { PollError("device · $it", stale = s != null) }

        if (m == null && s == null) {
            when {
                paused -> Box(Modifier.weight(1f).fillMaxWidth()) {
                    EmptyState("Paused", "Resume to read process and device metrics again.")
                }
                emptyPolls >= 3 -> Box(Modifier.weight(1f).fillMaxWidth()) {
                    EmptyState("Metrics unavailable", "The native core returned no counters; retrying every second.")
                }
                else -> Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                    CircularProgressIndicator()
                }
            }
        } else {
            Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(bottom = 20.dp)) {
                if (s != null) {
                    SectionHeader("Device", "device-wide, from /proc")
                    DeviceMemoryCard(s)
                    LoadCard(s)
                    DeviceCpuCard(s, devicePct)
                }
                if (m != null) {
                    SectionHeader("Process", processDetail(m))
                    MemoryCard(m)
                    CpuCard(m, cpuPercent(baseline, m))
                }
            }
        }
    }
}

@Composable
private fun SectionHeader(title: String, detail: String) {
    Row(
        Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 18.dp, bottom = 10.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(title, fontSize = 15.sp, fontWeight = FontWeight.SemiBold, color = MaterialTheme.colorScheme.onSurface)
        Text(
            detail, fontSize = 11.sp, fontFamily = FontFamily.Monospace,
            color = MaterialTheme.colorScheme.onSurfaceVariant, textAlign = TextAlign.End,
            maxLines = 2, overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).padding(start = 12.dp)
        )
    }
}

@Composable
private fun CardNote(text: String, top: Dp = 4.dp) {
    Text(
        text,
        fontSize = 11.sp,
        lineHeight = 15.sp,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = top, bottom = 10.dp)
    )
}

@Composable
private fun PercentCard(title: String, ratio: Float, caption: String, rows: @Composable ColumnScope.() -> Unit) {
    DiagCard(title) {
        rows()
        LinearProgressIndicator(
            progress = { ratio },
            modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 2.dp),
            trackColor = MaterialTheme.colorScheme.surfaceContainerHighest,
            gapSize = 0.dp,
            drawStopIndicator = {}
        )
        CardNote(caption, top = 8.dp)
    }
}

@Composable
private fun DeviceMemoryCard(s: SysInfo) {
    val ratio = if (s.memTotalKb > 0L) (s.memUsedKb.toDouble() / s.memTotalKb).toFloat().coerceIn(0f, 1f) else 0f
    val caption = if (s.memTotalKb <= 0L) "Memory counters unavailable" else
        String.format(Locale.US, "%.0f%% used", ratio.toDouble() * 100.0)
    val used = if (s.memTotalKb > 0L) fmtKibCount(s.memUsedKb) else "—"
    val swap = if (s.swapTotalKb > 0L) "${fmtKibCount(s.swapUsedKb)} / ${fmtKib(s.swapTotalKb)}" else "none"
    PercentCard("Device memory", ratio, caption) {
        FactRow("Total", fmtKib(s.memTotalKb))
        FactRow("Available", fmtKib(s.memAvailableKb))
        FactRow("Used", used)
        FactRow("Swap", swap)
    }
}

@Composable
private fun LoadCard(s: SysInfo) {
    DiagCard("Load average") {
        FactRow("1 min", fmtLoad(s.load1))
        FactRow("5 min", fmtLoad(s.load5))
        FactRow("15 min", fmtLoad(s.load15))
    }
}

@Composable
private fun DeviceCpuCard(s: SysInfo, pct: Double?) {
    DiagCard("Device CPU") {
        FactRow("Busy", if (pct == null) "—" else String.format(Locale.US, "%.1f %%", pct))
        FactRow("CPUs", if (s.ncpu > 0) s.ncpu.toString() else "—")
        FactRow("Uptime", fmtUptime(s.uptimeS))
        CardNote("Δbusy_ms / Δtotal_ms between consecutive samples")
    }
}

@Composable
private fun MemoryCard(m: Metrics) {
    val peak = maxOf(m.peakRssKb, m.rssKb)
    val ratio = if (peak > 0L) (m.rssKb.toDouble() / peak).toFloat().coerceIn(0f, 1f) else 0f
    val caption = if (peak <= 0L) "Memory counters unavailable" else
        String.format(Locale.US, "%.0f%% of this process's peak RSS", ratio.toDouble() * 100.0) +
            " · process memory, not device-wide"
    PercentCard("Memory", ratio, caption) {
        FactRow("RSS", fmtKib(m.rssKb))
        FactRow("Peak RSS", fmtKib(peak))
        FactRow("Virtual memory", fmtKib(m.vmKb))
    }
}

@Composable
private fun CpuCard(m: Metrics, pct: Double?) {
    DiagCard("CPU") {
        FactRow("User", fmtMs(m.cpuUserMs))
        FactRow("System", fmtMs(m.cpuSysMs))
        FactRow("Total", fmtMs(m.cpuTotalMs))
        FactRow("CPU / wall", if (pct == null) "—" else String.format(Locale.US, "%.1f %%", pct))
        FactRow("Sampled at", fmtWall(m.wallMs))
        CardNote("CPU time ÷ wall time since this screen opened · this process, not device CPU")
    }
}

/** Grouped MT-style info block; [FactRow] supplies the two-column rows. */
@Composable
private fun DiagCard(title: String, content: @Composable ColumnScope.() -> Unit) {
    Surface(
        color = MaterialTheme.colorScheme.surfaceContainer,
        shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 5.dp)
    ) {
        Column(Modifier.padding(bottom = 2.dp)) {
            Text(
                title, fontSize = 12.sp, fontWeight = FontWeight.Medium, color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 1.dp)
            )
            content()
        }
    }
}

@Composable
private fun PollError(message: String, stale: Boolean) {
    Text(
        if (stale) "poll failed · $message · showing last good sample" else "poll failed · $message",
        fontSize = 11.sp, color = MaterialTheme.colorScheme.error, maxLines = 2, overflow = TextOverflow.Ellipsis,
        modifier = Modifier.fillMaxWidth().background(MaterialTheme.colorScheme.error.copy(alpha = 0.10f))
            .padding(horizontal = 16.dp, vertical = 6.dp)
    )
}
