package org.agentej.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Tab
import androidx.compose.material3.TabRow
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.agentej.android.Outputs
import org.agentej.android.Util
import org.agentej.android.Workspace

private const val LIST_CAP = 5000
private const val MAX_OUT_DEFAULT = 1_073_741_824L
private const val IDLE = "inspect, extract, create or gzip"

private data class ArchiveEntry(val idx: String, val name: String, val size: Long, val dir: Boolean)

private class ArchiveForm {
    var path by mutableStateOf("")
    var kind by mutableStateOf("")
    var entries by mutableStateOf(emptyList<ArchiveEntry>())
    var listed by mutableStateOf(false)
    var extractOut by mutableStateOf("")
}

private class ToolsForm {
    var srcDir by mutableStateOf("")
    var createOut by mutableStateOf("")
    var createGzip by mutableStateOf(false)
    var gzipIn by mutableStateOf("")
    var gzipOut by mutableStateOf("")
    var maxOut by mutableStateOf(MAX_OUT_DEFAULT.toString())
}

/** "idx\tname\tsize\tdir"; malformed rows are dropped. */
private fun parseArchiveEntry(line: String): ArchiveEntry? {
    val p = line.split('\t', limit = 4)
    if (p.size < 4) return null
    return ArchiveEntry(p[0], p[1], p[2].toLongOrNull() ?: 0L, p[3] == "1")
}

/** Tolerates the bridge's lowercase names and a few common aliases. */
private fun kindLabel(raw: String): String {
    return when (raw.trim().uppercase()) {
        "ZIP", "ARCHIVE_ZIP" -> "ZIP"
        "TAR", "ARCHIVE_TAR" -> "TAR"
        "GZIP", "ARCHIVE_GZIP", "GZ", "TGZ", "TAR.GZ" -> "GZIP"
        else -> "UNKNOWN"
    }
}

private fun failureText(e: Throwable): String =
    e.message?.lineSequence()?.firstOrNull()?.takeIf { it.isNotBlank() } ?: e::class.java.simpleName

private fun defaultExtractTarget(path: String): String {
    if (path.isBlank()) return ""
    val dir = Util.parent(path).takeIf { java.io.File(it).canWrite() } ?: Workspace.output
    return Util.join(dir, Outputs.base(path) + "_unpacked")
}

/** Compress: "<name>.gz"; decompress: strip .gz; .tar.gz and .tgz become .tar. */
private fun defaultGzipTarget(input: String, compress: Boolean): String {
    val name = input.substringAfterLast('/')
    val out = when {
        compress -> "$name.gz"
        name.endsWith(".tgz", true) -> name.dropLast(4) + ".tar"
        name.endsWith(".gz", true) -> name.dropLast(3)
        else -> "$name.out"
    }
    return Outputs.beside(input, out.ifEmpty { "out" })
}

@Composable
fun ArchiveScreen(initialPath: String = "", onBack: () -> Unit) {
    val cs = MaterialTheme.colorScheme
    val scope = rememberCoroutineScope()
    val a = remember { ArchiveForm().apply { path = initialPath } }
    val t = remember { ToolsForm() }
    var tab by rememberSaveable { mutableIntStateOf(0) }
    var busy by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf<String?>(null) }
    var status by remember { mutableStateOf(IDLE) }

    fun <T> io(block: () -> T, onOk: (T) -> Unit) {
        scope.launch {
            busy = true
            error = null
            val result = withContext(Dispatchers.IO) { runCatching(block) }
            busy = false
            result.onSuccess(onOk)
            result.onFailure { error = failureText(it); status = "failed" }
        }
    }

    fun applyRc(text: String) {
        val rc = Util.parseRc(text)
        if (rc.ok) {
            error = null
            status = rc.detail.ifBlank { "done" }
        } else {
            error = rc.detail.ifBlank { "native call failed (rc=${rc.code})" }
            status = "failed (rc=${rc.code})"
        }
    }

    fun editPath(value: String) {
        if (value == a.path) return
        a.path = value; a.kind = ""; a.entries = emptyList(); a.listed = false
        error = null; status = IDLE
    }

    fun detect() {
        val p = a.path.trim()
        if (p.isEmpty()) { error = "Enter an archive path first."; return }
        io({ Native.archiveKind(p) }) { raw ->
            if (a.path.trim() != p) return@io
            a.kind = kindLabel(raw)
            status = "detected ${a.kind}"
            if (a.kind == "UNKNOWN")
                error = "Content is not ZIP, TAR or GZIP. RAR, 7z, XZ and BZIP2 are not supported natively."
        }
    }

    fun list() {
        val p = a.path.trim()
        if (p.isEmpty()) { error = "Enter an archive path first."; return }
        io({
            kindLabel(Native.archiveKind(p)) to Native.archiveList(p)?.mapNotNull(::parseArchiveEntry)
        }) { (k, rows) ->
            if (a.path.trim() != p) return@io
            a.kind = k
            a.entries = rows ?: emptyList()
            a.listed = rows != null
            if (rows == null) {
                status = "list failed"
                error = "Can't open this archive: corrupt header, unsupported format (RAR/7z/XZ/BZIP2) or unreadable file."
            } else status = "${rows.size} entries · $k"
        }
    }

    fun extract() {
        val p = a.path.trim()
        if (p.isEmpty()) { error = "Enter an archive path first."; return }
        val typed = a.extractOut.trim()
        io({
            val dest = typed.ifBlank { defaultExtractTarget(p) }
            dest to Native.archiveExtract(p, dest)
        }) { (dest, rc) ->
            if (a.extractOut.trim() == typed) a.extractOut = dest
            applyRc(rc)
        }
    }

    fun create() {
        val src = t.srcDir.trim()
        if (src.isEmpty()) { error = "Enter the folder to pack."; return }
        val typed = t.createOut.trim()
        val gzip = t.createGzip
        io({
            val dest = typed.ifBlank {
                Outputs.inWorkspace(Workspace.output, Outputs.base(src) + if (gzip) ".tar.gz" else ".tar")
            }
            dest to Native.archiveCreate(src, dest, gzip)
        }) { (dest, rc) ->
            if (t.createOut.trim() == typed) t.createOut = dest
            applyRc(rc)
        }
    }

    fun gzip(compress: Boolean) {
        val input = t.gzipIn.trim().ifBlank { a.path.trim() }
        if (input.isEmpty()) { error = "Enter a GZIP input file or set a path on the ARCHIVE tab."; return }
        val typed = t.gzipOut.trim()
        val cap = if (compress) MAX_OUT_DEFAULT
        else t.maxOut.trim().let { it.toLongOrNull() ?: if (it.isEmpty()) MAX_OUT_DEFAULT else null }
        if (cap == null || cap <= 0L) { error = "maxOut must be a positive byte count (default 1 GiB)."; return }
        if (!compress) t.maxOut = cap.toString()
        io({
            val dest = typed.ifBlank { defaultGzipTarget(input, compress) }
            dest to if (compress) Native.gzipCompress(input, dest)
            else Native.gzipDecompress(input, dest, cap)
        }) { (dest, rc) ->
            if (t.gzipOut.trim() == typed) t.gzipOut = dest
            applyRc(rc)
        }
    }

    val subtitle = if (busy) "working…" else status

    Column(Modifier.fillMaxSize().background(cs.background).safeDrawingPadding()) {
        Surface(color = cs.surface) {
            Column(Modifier.fillMaxWidth()) {
                EjTopBar(
                    title = "Archive Tools", subtitle = subtitle,
                    leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
                )
                TabRow(selectedTabIndex = tab, containerColor = cs.surface) {
                    listOf("ARCHIVE", "TOOLS").forEachIndexed { i, label ->
                        Tab(selected = tab == i,
                            onClick = { tab = i; error = null; status = IDLE },
                            text = { Text(label, fontSize = 11.sp) })
                    }
                }
            }
        }
        if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
        else HorizontalDivider(color = cs.outlineVariant)

        if (tab == 0) ArchiveTab(a, error, busy, ::editPath, ::detect, ::list, ::extract)
        else ToolsTab(t, error, busy, ::create, { gzip(true) }, { gzip(false) })
    }
}

@Composable
private fun ArchiveTab(
    a: ArchiveForm, error: String?, busy: Boolean,
    onPath: (String) -> Unit, onDetect: () -> Unit, onList: () -> Unit, onExtract: () -> Unit
) {
    val cs = MaterialTheme.colorScheme
    val shown = remember(a.entries) { a.entries.take(LIST_CAP) }

    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
        item {
            ArchiveCard {
                ArchiveField(a.path, onPath, "Archive file", "/sdcard/Download/file.zip · .tar · .tar.gz · .gz")
                Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                    TextButton(enabled = !busy, onClick = onDetect) { Text("DETECT", fontSize = 11.sp) }
                    TextButton(enabled = !busy, onClick = onList) { Text("LIST", fontSize = 11.sp) }
                }
                Row(Modifier.padding(horizontal = 16.dp, vertical = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                    KindBadge(a.kind)
                    Text(
                        when { a.kind.isEmpty() -> "kind not detected"; a.listed -> "${a.entries.size} entries"
                            else -> "detected, not listed" },
                        fontSize = 11.sp, color = cs.onSurfaceVariant, modifier = Modifier.padding(start = 10.dp)
                    )
                }
                NoteLine(
                    when (a.kind) {
                        "ZIP" -> "ZIP container: stored or deflate entries; listing is header-only."
                        "TAR" -> "TAR container: ustar, PAX and GNU long names."
                        "GZIP" -> "GZIP stream: one synthetic entry. A .tar.gz must be decompressed on the TOOLS tab first."
                        "UNKNOWN" -> "Not ZIP, TAR or GZIP — RAR, 7z, XZ and BZIP2 are out of scope."
                        else -> "Detected by content, not by extension."
                    }
                )
                ArchiveField(a.extractOut, { a.extractOut = it }, "Extract to folder",
                    "blank = <archive>_unpacked next to it (or EJ/output)")
                Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                    TextButton(enabled = !busy, onClick = onExtract) { Text("EXTRACT ALL", fontSize = 11.sp) }
                    Text("unsafe paths skipped · existing files kept", fontSize = 9.sp,
                        color = cs.onSurfaceVariant, modifier = Modifier.padding(start = 4.dp))
                }
            }
        }
        error?.let { item { ErrorCard(it) } }
        item {
            Text(
                "ENTRIES" + if (a.listed) " · ${a.entries.size}" else "",
                fontSize = 10.sp, fontWeight = FontWeight.SemiBold, fontFamily = FontFamily.Monospace,
                color = cs.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 4.dp)
            )
        }
        when {
            !a.listed -> item { NoteLine("LIST reads headers only — names, sizes and directory flags, no extraction.") }
            a.entries.isEmpty() -> item { NoteLine("The container opened but has no entries.") }
            else -> {
                items(shown, key = { it.idx }) { EntryRow(it) }
                if (shown.size < a.entries.size) item {
                    NoteLine("Showing the first $LIST_CAP of ${a.entries.size} entries. EXTRACT ALL still processes every entry.")
                }
            }
        }
    }
}

@Composable
private fun ToolsTab(
    t: ToolsForm, error: String?, busy: Boolean,
    onCreate: () -> Unit, onCompress: () -> Unit, onDecompress: () -> Unit
) {
    val cs = MaterialTheme.colorScheme
    val cap = t.maxOut.trim().toLongOrNull()
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(bottom = 24.dp)) {
        error?.let { ErrorCard(it) }
        ArchiveCard {
            ArchiveField(t.srcDir, { t.srcDir = it }, "Source folder", "/sdcard/Download/folder")
            ArchiveField(t.createOut, { t.createOut = it }, "Output archive", createPlaceholder(t.srcDir, t.createGzip))
            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                Switch(checked = t.createGzip, onCheckedChange = { t.createGzip = it }, enabled = !busy)
                Column(Modifier.weight(1f).padding(start = 10.dp)) {
                    Text(if (t.createGzip) "gzip (.tar.gz)" else "plain TAR (.tar)", fontSize = 12.sp)
                    Text(if (t.createGzip) "compressed TAR, one gzip member" else "uncompressed ustar",
                        fontSize = 9.sp, color = cs.onSurfaceVariant)
                }
            }
            Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                TextButton(enabled = !busy, onClick = onCreate) { Text("CREATE", fontSize = 11.sp) }
            }
            NoteLine("Sorted names, mtime and uid/gid 0 make identical archives. The switch decides gzip; an explicit output is replaced, a blank one gets a free name.")
        }
        ArchiveCard {
            ArchiveField(t.gzipIn, { t.gzipIn = it }, "GZIP input", "blank = archive file on the ARCHIVE tab")
            ArchiveField(t.gzipOut, { t.gzipOut = it }, "Output file", "blank = next to the input (.gz, or without .gz)")
            ArchiveField(t.maxOut, { t.maxOut = it }, "Max decompressed bytes", "1073741824 = 1 GiB")
            Text(
                when {
                    t.maxOut.isBlank() -> "Decompress cap: 1 GiB (default)"
                    cap == null || cap <= 0L -> "Enter a positive byte count"
                    else -> "Decompress cap: ${Util.humanSize(cap)}"
                },
                fontSize = 9.sp,
                color = if (t.maxOut.isNotBlank() && (cap == null || cap <= 0L)) cs.error else cs.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 2.dp)
            )
            Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                TextButton(enabled = !busy, onClick = onCompress) { Text("COMPRESS", fontSize = 11.sp) }
                TextButton(enabled = !busy, onClick = onDecompress) { Text("DECOMPRESS", fontSize = 11.sp) }
            }
            NoteLine("GZIP is one stream: the ARCHIVE tab shows one synthetic <name>.out entry, not a tree.")
            NoteLine("A .tar.gz is detected as GZIP: DECOMPRESS it here, then LIST the .tar. Multi-member gzip is concatenated and CRC-checked.")
            NoteLine("RAR, 7z, XZ and BZIP2 are not supported natively; convert them to ZIP or TAR first.")
            NoteLine("maxOut defaults to 1 GiB; the core clamps values above 4 GiB.")
        }
    }
}

private fun createPlaceholder(src: String, gzip: Boolean) =
    "blank = EJ/output/" + (if (src.isBlank()) "<folder>" else Outputs.base(src)) +
        (if (gzip) ".tar.gz" else ".tar")

@Composable
private fun ArchiveCard(content: @Composable ColumnScope.() -> Unit) {
    Surface(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 6.dp),
        shape = RoundedCornerShape(10.dp), color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Column(Modifier.padding(vertical = 10.dp), verticalArrangement = Arrangement.spacedBy(2.dp), content = content)
    }
}

@Composable
private fun ArchiveField(value: String, onChange: (String) -> Unit, label: String, placeholder: String) {
    OutlinedTextField(
        value = value, onValueChange = onChange, singleLine = true,
        label = { Text(label, fontSize = 10.sp) },
        placeholder = {
            Text(placeholder, fontSize = 11.sp, fontFamily = FontFamily.Monospace,
                maxLines = 1, overflow = TextOverflow.Ellipsis)
        },
        textStyle = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 12.sp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp)
    )
}

@Composable
private fun KindBadge(kind: String) {
    val c = Ej.colors
    val cs = MaterialTheme.colorScheme
    val bg = when (kind) {
        "ZIP" -> c.tileZip; "TAR" -> c.tileArsc; "GZIP" -> c.tileSo
        else -> cs.surfaceContainerHighest
    }
    val fg = if (kind.isEmpty() || kind == "UNKNOWN") cs.onSurfaceVariant else c.tileGlyph
    Column(Modifier.clip(RoundedCornerShape(5.dp)).background(bg).padding(horizontal = 8.dp, vertical = 3.dp)) {
        Text(kind.ifEmpty { "—" }, fontSize = 9.sp, fontWeight = FontWeight.Bold,
            fontFamily = FontFamily.Monospace, color = fg)
    }
}

@Composable
private fun ErrorCard(message: String) {
    val cs = MaterialTheme.colorScheme
    Surface(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 6.dp),
        shape = RoundedCornerShape(8.dp), color = cs.error.copy(alpha = 0.10f),
        border = BorderStroke(1.dp, cs.error.copy(alpha = 0.45f))) {
        Text("ERROR\n$message", fontSize = 11.sp, lineHeight = 16.sp,
            color = cs.error, modifier = Modifier.padding(12.dp))
    }
}

@Composable
private fun NoteLine(text: String) {
    Text(text, fontSize = 10.sp, lineHeight = 15.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 3.dp))
}

@Composable
private fun EntryRow(e: ArchiveEntry) {
    val cs = MaterialTheme.colorScheme
    Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 5.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Text(e.idx, fontSize = 9.sp, fontFamily = FontFamily.Monospace,
            color = Ej.colors.gutter, maxLines = 1, modifier = Modifier.width(36.dp))
        Text(e.name, fontSize = 11.sp, fontFamily = FontFamily.Monospace,
            color = if (e.dir) cs.primary else cs.onSurface,
            maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
        Text(if (e.dir) "DIR" else Util.compactSize(e.size), fontSize = 9.sp,
            fontFamily = FontFamily.Monospace,
            color = if (e.dir) Ej.colors.warning else cs.onSurfaceVariant,
            modifier = Modifier.padding(start = 10.dp))
    }
}
