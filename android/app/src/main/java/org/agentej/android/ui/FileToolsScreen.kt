package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.ScrollableTabRow
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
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
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.agentej.android.Util
import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale

/* MT-style File tools over the frozen fileutil JNI. Reports are JSON with a
 * numeric status (or "-1<TAB>detail"); nothing renders as success without 0. */

private const val FIELD_MAX = 4096
private val MONO = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 12.sp)
private val TABS = listOf("HASH", "RENAME", "PERMISSIONS", "DUPLICATES", "STORAGE", "SPLIT/JOIN")
private val HASH_ALGOS = listOf("md5" to "MD5", "sha1" to "SHA-1", "sha256" to "SHA-256", "crc32" to "CRC32")

private class Tool {
    var busy by mutableStateOf(false)
    var error by mutableStateOf<String?>(null)
    var result by mutableStateOf<JSONObject?>(null)
}

private class FileToolsSession {
    var hashPath by mutableStateOf("")
    var hashRunPath by mutableStateOf("")
    var hashAlgos by mutableStateOf(setOf("md5", "sha1", "sha256", "crc32"))
    val hash = Tool()
    var renameDir by mutableStateOf("")
    var renameFind by mutableStateOf("")
    var renameReplace by mutableStateOf("")
    var renamePrefix by mutableStateOf("")
    var renameSuffix by mutableStateOf("")
    var renameStart by mutableStateOf("1")
    var renameRecursive by mutableStateOf(false)
    var renameDry by mutableStateOf(true)
    val rename = Tool()
    var permPath by mutableStateOf("")
    var permMode by mutableStateOf("755")
    var permUid by mutableStateOf("-1")
    var permGid by mutableStateOf("-1")
    var permRecursive by mutableStateOf(false)
    val perm = Tool()
    var dupeRoot by mutableStateOf("")
    var dupeMin by mutableStateOf("1")
    var dupeMax by mutableStateOf("10000")
    var dupeOpen by mutableStateOf(setOf<Int>())
    val dupe = Tool()
    var usageRoot by mutableStateOf("")
    var usageDepth by mutableStateOf("1")
    var usageLimit by mutableStateOf("20")
    val usage = Tool()
    var splitPath by mutableStateOf("")
    var splitPrefix by mutableStateOf("")
    var chunk by mutableStateOf("1048576")
    var joinPrefix by mutableStateOf("")
    var joinOut by mutableStateOf("")
    var joinParts by mutableStateOf("")
    val split = Tool()
    val join = Tool()
    val anyBusy get() = hash.busy || rename.busy || perm.busy || dupe.busy || usage.busy || split.busy || join.busy
}

/** MT-style file tools: hash, batch rename, permissions, duplicates, usage, split/join. */
@Composable
fun FileToolsScreen(onBack: () -> Unit) {
    val scope = rememberCoroutineScope()
    val s = remember { FileToolsSession() }
    var tab by rememberSaveable { mutableIntStateOf(0) }
    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        Surface(color = MaterialTheme.colorScheme.surface) {
            Column(Modifier.fillMaxWidth()) {
                EjTopBar(
                    title = "File tools", subtitle = "Absolute paths · all work runs in the native core",
                    leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
                )
                ScrollableTabRow(selectedTabIndex = tab, containerColor = MaterialTheme.colorScheme.surface, edgePadding = 0.dp) {
                    TABS.forEachIndexed { i, label -> Tab(tab == i, { tab = i }, text = { Text(label, fontSize = 10.sp) }) }
                }
            }
        }
        if (s.anyBusy) LinearProgressIndicator(Modifier.fillMaxWidth())
        else HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
        when (tab) {
            0 -> HashPane(s, scope)
            1 -> RenamePane(s, scope)
            2 -> PermPane(s, scope)
            3 -> DupePane(s, scope)
            4 -> UsagePane(s, scope)
            else -> SplitJoinPane(s, scope)
        }
    }
}

@Composable
private fun HashPane(s: FileToolsSession, scope: CoroutineScope) {
    val context = LocalContext.current
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
        item { Intro("HASH", "Streams the file through the native core; symlinks and non-regular files are refused.") }
        item { Column(Modifier.padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Input("File path", s.hashPath, { s.hashPath = it }, "/sdcard/Download/app.apk", !s.hash.busy)
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                HASH_ALGOS.forEach { (key, label) ->
                    FilterChip(key in s.hashAlgos, { s.hashAlgos = if (key in s.hashAlgos) s.hashAlgos - key else s.hashAlgos + key },
                        label = { Text(label, fontSize = 11.sp) }, enabled = !s.hash.busy)
                }
            }
            Run("RUN HASH", s.hash.busy, s.hashPath.isNotBlank() && s.hashAlgos.isNotEmpty()) {
                val mask = HASH_ALGOS.map { it.first }.filter { it in s.hashAlgos }.joinToString(",")
                s.hashRunPath = s.hashPath.trim()
                scope.runJson(s.hash, "hash", ::hashJson) { Native.hashFile(s.hashRunPath, mask) }
            }
        } }
        s.hash.error?.let { item { ErrorCard(it) } }
        s.hash.result?.let { r ->
            item { InfoCard("Digests", s.hashRunPath) {
                HASH_ALGOS.forEach { (key, label) ->
                    val token = r.str(key)
                    if (token.isNotEmpty()) Text("$label=$token", fontSize = 10.sp, fontFamily = FontFamily.Monospace,
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 1.dp))
                }
                Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), horizontalArrangement = Arrangement.End) {
                    IconBtn(EjIcons.Copy, "Copy hashes", onClick = {
                        copyText(context, HASH_ALGOS.mapNotNull { (k, l) ->
                            r.str(k).takeIf { it.isNotEmpty() }?.let { "$l=$it" }
                        }.joinToString("\n"))
                    })
                }
            } }
        }
    }
}

@Composable
private fun RenamePane(s: FileToolsSession, scope: CoroutineScope) {
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
        item { Intro("RENAME", "Literal find/replace of base names, wrapped by prefix/suffix. %d or %0Nd expands a counter; batches are two-phase and never overwrite.") }
        item { Column(Modifier.padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Input("Directory", s.renameDir, { s.renameDir = it }, "/sdcard/Download", !s.rename.busy)
            Input("Find (literal)", s.renameFind, { s.renameFind = it }, "IMG_", !s.rename.busy)
            Input("Replace", s.renameReplace, { s.renameReplace = it }, "photo_", !s.rename.busy)
            Input("Prefix", s.renamePrefix, { s.renamePrefix = it }, "", !s.rename.busy)
            Input("Suffix", s.renameSuffix, { s.renameSuffix = it }, "", !s.rename.busy)
            Input("Start number", s.renameStart, { s.renameStart = it }, "1", !s.rename.busy, ::digits)
            Toggle("Recursive", s.renameRecursive, !s.rename.busy) { s.renameRecursive = it }
            Toggle("Dry run (plan only)", s.renameDry, !s.rename.busy) { s.renameDry = it }
            val transform = s.renameFind.isNotEmpty() || s.renamePrefix.isNotEmpty() || s.renameSuffix.isNotEmpty()
            Run(if (s.renameDry) "PREVIEW" else "RENAME", s.rename.busy, s.renameDir.isNotBlank() && transform) {
                scope.runJson(s.rename, "rename") {
                    Native.batchRename(s.renameDir.trim(), s.renameFind, s.renameReplace, s.renamePrefix, s.renameSuffix,
                        s.renameStart.toIntOrNull() ?: 1, s.renameDry, s.renameRecursive)
                }
            }
        } }
        s.rename.error?.let { item { ErrorCard(it) } }
        s.rename.result?.let { r ->
            val dry = r.optBoolean("dry_run")
            item { FactsCard(if (dry) "Dry-run plan" else "Rename report", r.str("dir"), listOf(
                "Scanned" to "${r.optLong("scanned")}", "Matched" to "${r.optLong("matched")}",
                (if (dry) "Planned" else "Renamed") to "${r.optLong("renamed")}",
                "Skipped" to "${r.optLong("skipped")}", "Failed" to "${r.optLong("failed")}"
            ) + if (r.optBoolean("truncated")) listOf("Notice" to "change list truncated") else emptyList()) }
            val changes = r.arr("changes")
            if (changes.length() > 0) {
                item { Label("CHANGES · ${changes.length()}") }
                items(changes.length()) { i -> changes.optJSONObject(i)?.let { RenameRow(it) } }
            } else item { Hint("No file names matched the transform.") }
        }
    }
}

@Composable
private fun PermPane(s: FileToolsSession, scope: CoroutineScope) {
    val uid = s.permUid.toIntOrNull()
    val gid = s.permGid.toIntOrNull()
    val modeOk = s.permMode.toIntOrNull(8)?.let { it in 0..0xFFF } == true
    val chownOk = uid != null && gid != null && uid >= -1 && gid >= -1 && (uid != -1 || gid != -1)
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
        item { Intro("PERMISSIONS", "Octal chmod and numeric chown, optionally recursive. Symlinks are never followed and chmod leaves them alone.") }
        item { Hint("This app runs as its own UID. chown, and chmod on other apps' files, need root; without it the core counts failures instead of reporting success.", warning = true) }
        item { Column(Modifier.padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Input("Path", s.permPath, { s.permPath = it }, "/sdcard/Download/app.apk", !s.perm.busy)
            Input("Octal mode", s.permMode, { s.permMode = it }, "755", !s.perm.busy, ::octal)
            Input("Owner uid (-1 keeps)", s.permUid, { s.permUid = it }, "-1", !s.perm.busy, ::signed)
            Input("Group gid (-1 keeps)", s.permGid, { s.permGid = it }, "-1", !s.perm.busy, ::signed)
            Toggle("Recursive", s.permRecursive, !s.perm.busy) { s.permRecursive = it }
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Run("CHMOD", s.perm.busy, s.permPath.isNotBlank() && modeOk, Modifier.weight(1f)) {
                    scope.runJson(s.perm, "chmod") { Native.chmodPath(s.permPath.trim(), s.permMode.toIntOrNull(8) ?: 0, s.permRecursive) }
                }
                Run("CHOWN", s.perm.busy, s.permPath.isNotBlank() && chownOk, Modifier.weight(1f)) {
                    scope.runJson(s.perm, "chown") { Native.chownPath(s.permPath.trim(), uid ?: -1, gid ?: -1, s.permRecursive) }
                }
            }
            if (!modeOk) Hint("Mode must be 1–4 octal digits, e.g. 755 or 0644.")
            if (!chownOk && s.permPath.isNotBlank()) Hint("Set a uid or gid other than -1 for chown.")
        } }
        s.perm.error?.let { item { ErrorCard(it) } }
        s.perm.result?.let { r ->
            val chmod = r.has("mode")
            item { FactsCard("${if (chmod) "CHMOD" else "CHOWN"} result", if (r.optBoolean("recursive")) "recursive" else "single path", listOf(
                "Path" to r.str("path"),
                "Target" to (if (chmod) "mode ${r.str("mode")}" else "uid ${r.optInt("uid", -1)} · gid ${r.optInt("gid", -1)}"),
                "Changed" to "${r.optLong("changed")}", "Failed" to "${r.optLong("failed")}", "Skipped" to "${r.optLong("skipped")}"
            ), warning = if (r.optLong("failed") > 0L) "${r.optLong("failed")} entries failed — check root and the path." else null) }
        }
    }
}

@Composable
private fun DupePane(s: FileToolsSession, scope: CoroutineScope) {
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
        item { Intro("DUPLICATES", "Groups by size first, then SHA-256. Hard links are skipped; the scan stops at the candidate cap.") }
        item { Column(Modifier.padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Input("Root directory", s.dupeRoot, { s.dupeRoot = it }, "/sdcard/Download", !s.dupe.busy)
            Input("Minimum size (bytes)", s.dupeMin, { s.dupeMin = it }, "1", !s.dupe.busy, ::digits)
            Input("Max candidate files", s.dupeMax, { s.dupeMax = it }, "10000", !s.dupe.busy, ::digits)
            Run("FIND DUPLICATES", s.dupe.busy, s.dupeRoot.isNotBlank()) {
                s.dupeOpen = emptySet()
                scope.runJson(s.dupe, "duplicate scan") {
                    Native.findDuplicates(s.dupeRoot.trim(), s.dupeMin.toLongOrNull() ?: 1L,
                        (s.dupeMax.toIntOrNull() ?: 10000).coerceIn(1, 200000))
                }
            }
        } }
        s.dupe.error?.let { item { ErrorCard(it) } }
        s.dupe.result?.let { r ->
            val groups = r.arr("duplicates")
            item { FactsCard("Duplicate scan", r.str("root"), listOf(
                "Scanned" to "${r.optLong("scanned")}", "Candidates" to "${r.optLong("candidates")}",
                "Hard links skipped" to "${r.optLong("hardlinks_skipped")}", "Groups" to "${groups.length()}",
                "Duplicate files" to "${r.optLong("duplicate_files")}",
                "Wasted" to "${Util.humanSize(r.optLong("wasted_bytes"))} · ${r.optLong("wasted_bytes")} B",
                "Hash errors" to "${r.optLong("hash_errors")}"
            ) + if (r.optBoolean("truncated")) listOf("Notice" to "candidate list truncated") else emptyList()) }
            if (groups.length() == 0) item { Hint("No byte-identical duplicates at or above the minimum size.") }
            else {
                item { Label("GROUPS · tap to expand ${groups.length()}") }
                items(groups.length()) { i ->
                    groups.optJSONObject(i)?.let { g -> DupeCard(g, i in s.dupeOpen) { s.dupeOpen = if (i in s.dupeOpen) s.dupeOpen - i else s.dupeOpen + i } }
                }
            }
        }
    }
}

@Composable
private fun UsagePane(s: FileToolsSession, scope: CoroutineScope) {
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
        item { Intro("STORAGE", "Apparent-size usage under one root. Deeper files still count in ancestors; symlinks are never followed.") }
        item { Column(Modifier.padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Input("Root directory", s.usageRoot, { s.usageRoot = it }, "/sdcard/Download", !s.usage.busy)
            Input("Depth 0–4", s.usageDepth, { s.usageDepth = it }, "1", !s.usage.busy, { v -> v.filter { it in '0'..'4' }.take(1) })
            Input("Top entries (1–1000)", s.usageLimit, { s.usageLimit = it }, "20", !s.usage.busy, ::digits)
            Run("ANALYZE", s.usage.busy, s.usageRoot.isNotBlank()) {
                scope.runJson(s.usage, "disk usage") {
                    Native.diskUsage(s.usageRoot.trim(), (s.usageDepth.toIntOrNull() ?: 1).coerceIn(0, 4),
                        (s.usageLimit.toIntOrNull() ?: 20).coerceIn(1, 1000))
                }
            }
        } }
        s.usage.error?.let { item { ErrorCard(it) } }
        s.usage.result?.let { r ->
            item { FactsCard("Usage", r.str("root"), listOf(
                "Total" to "${Util.humanSize(r.optLong("total_bytes"))} · ${r.optLong("total_bytes")} B",
                "Files" to "${r.optLong("total_files")}", "Directories" to "${r.optLong("dirs")}",
                "Read errors" to "${r.optLong("errors")}"
            ) + if (r.optBoolean("truncated")) listOf("Notice" to "traversal stopped at the entry cap; totals are partial") else emptyList()) }
            val top = r.arr("top")
            if (top.length() == 0) item { Hint("No directories were reported at this depth.") }
            else {
                item { Label("TOP DIRECTORIES · ${top.length()}") }
                items(top.length()) { i -> top.optJSONObject(i)?.let { UsageBar(it, r.optLong("total_bytes")) } }
            }
        }
    }
}

@Composable
private fun SplitJoinPane(s: FileToolsSession, scope: CoroutineScope) {
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
        item { Intro("SPLIT / JOIN", "Parts are named <prefix>.partNNN (001 upward). Split never overwrites a part; join never overwrites the output.") }
        item { Label("SPLIT") }
        item { Column(Modifier.padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Input("File to split", s.splitPath, { s.splitPath = it }, "/sdcard/Download/big.zip", !s.split.busy)
            Input("Output prefix", s.splitPrefix, { s.splitPrefix = it }, "/sdcard/Download/big.zip", !s.split.busy)
            Input("Chunk size (bytes)", s.chunk, { s.chunk = it }, "1048576", !s.split.busy, ::digits)
            Run("SPLIT", s.split.busy, s.splitPath.isNotBlank() && s.splitPrefix.isNotBlank() && (s.chunk.toLongOrNull() ?: 0L) > 0L) {
                scope.runJson(s.split, "split") { Native.splitFile(s.splitPath.trim(), s.splitPrefix.trim(), s.chunk.toLongOrNull() ?: 0L) }
            }
        } }
        s.split.error?.let { item { ErrorCard(it) } }
        s.split.result?.let { r -> item { IoCard("SPLIT", r) } }
        item { HorizontalDivider(Modifier.padding(vertical = 10.dp), color = MaterialTheme.colorScheme.outlineVariant) }
        item { Label("JOIN") }
        item { Column(Modifier.padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Input("Parts prefix", s.joinPrefix, { s.joinPrefix = it }, "/sdcard/Download/big.zip", !s.join.busy)
            Input("Output file", s.joinOut, { s.joinOut = it }, "/sdcard/Download/big-joined.zip", !s.join.busy)
            Input("Number of parts", s.joinParts, { s.joinParts = it }, "3", !s.join.busy, ::digits)
            Run("JOIN", s.join.busy, s.joinPrefix.isNotBlank() && s.joinOut.isNotBlank() && (s.joinParts.toIntOrNull() ?: 0) > 0) {
                scope.runJson(s.join, "join") { Native.joinFile(s.joinPrefix.trim(), s.joinOut.trim(), s.joinParts.toIntOrNull() ?: 0) }
            }
        } }
        s.join.error?.let { item { ErrorCard(it) } }
        s.join.result?.let { r -> item { IoCard("JOIN", r) } }
    }
}

@Composable
private fun IoCard(kind: String, r: JSONObject) {
    val split = kind == "SPLIT"
    FactsCard("$kind result", facts = listOf(
        "Source" to r.str(if (split) "path" else "prefix"), "Target" to r.str(if (split) "out_prefix" else "out"),
        "Parts" to "${r.optLong("parts")}", "Bytes" to "${Util.humanSize(r.optLong("bytes"))} · ${r.optLong("bytes")} B"
    ) + if (split) listOf("Chunk" to "${Util.humanSize(r.optLong("chunk_size"))} · ${r.optLong("chunk_size")} B") else emptyList())
}

@Composable
private fun RenameRow(c: JSONObject) {
    val status = c.str("status").ifBlank { "unknown" }
    val color = when (status) {
        "renamed" -> Ej.colors.success; "planned" -> Ej.colors.warning
        "failed" -> MaterialTheme.colorScheme.error; else -> MaterialTheme.colorScheme.onSurfaceVariant
    }
    Surface(color = MaterialTheme.colorScheme.surfaceContainerLow, shape = RoundedCornerShape(6.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 3.dp)) {
        Column(Modifier.padding(horizontal = 12.dp, vertical = 7.dp)) {
            Text(status.uppercase(Locale.US), fontSize = 9.sp, fontWeight = FontWeight.Bold, color = color)
            Text(c.str("from").substringAfterLast('/'), fontSize = 11.sp, fontFamily = FontFamily.Monospace, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text("→ ${c.str("to").substringAfterLast('/')}", fontSize = 11.sp, fontFamily = FontFamily.Monospace, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (c.str("error").isNotEmpty()) Text(c.str("error"), fontSize = 10.sp, color = MaterialTheme.colorScheme.error, maxLines = 2, overflow = TextOverflow.Ellipsis)
        }
    }
}

@Composable
private fun DupeCard(g: JSONObject, open: Boolean, onToggle: () -> Unit) {
    val files = g.arr("files")
    Surface(color = MaterialTheme.colorScheme.surfaceContainer, shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp)) {
        Column {
            Row(Modifier.fillMaxWidth().clickable(onClick = onToggle).padding(horizontal = 14.dp, vertical = 10.dp),
                verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text("${g.optInt("count")} × ${Util.humanSize(g.optLong("size"))}", fontSize = 12.sp, fontFamily = FontFamily.Monospace)
                    Text(files.optString(0, "").trimEnd('/').substringAfterLast('/'), fontSize = 10.sp,
                        color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                Text("−${Util.humanSize(g.optLong("wasted"))}", fontSize = 10.sp, color = Ej.colors.warning, modifier = Modifier.padding(end = 10.dp))
                Text(if (open) "▾" else "▸", fontSize = 14.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            if (open) {
                val shown = minOf(files.length(), 200)
                for (i in 0 until shown) Text(
                    files.optString(i), fontSize = 9.5.sp, lineHeight = 13.sp, fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 2, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 14.dp, bottom = 6.dp))
                if (files.length() > shown) Text("… +${files.length() - shown} more paths",
                    fontSize = 9.5.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(start = 16.dp, bottom = 6.dp))
            }
        }
    }
}

@Composable
private fun UsageBar(e: JSONObject, total: Long) {
    val bytes = e.optLong("bytes")
    val ratio = if (total > 0L) (bytes.toDouble() / total).toFloat().coerceIn(0f, 1f) else 0f
    Column(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(e.str("path"), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
                modifier = Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(Util.humanSize(bytes), fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(start = 8.dp))
        }
        LinearProgressIndicator(progress = { ratio }, modifier = Modifier.fillMaxWidth().padding(top = 4.dp),
            trackColor = MaterialTheme.colorScheme.surfaceContainerHighest, gapSize = 0.dp, drawStopIndicator = {})
        Text("${pct(bytes, total)} of total · ${e.optLong("files")} files · depth ${e.optInt("depth")}",
            fontSize = 9.sp, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(top = 2.dp))
    }
}

@Composable
private fun Intro(title: String, note: String) {
    Column(Modifier.padding(start = 16.dp, end = 16.dp, top = 14.dp, bottom = 4.dp)) {
        Text(title, fontSize = 15.sp, fontWeight = FontWeight.SemiBold)
        Text(note, fontSize = 11.sp, lineHeight = 15.sp, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(top = 3.dp))
    }
}

@Composable
private fun Label(text: String) = Text(
    text, fontSize = 10.sp, fontWeight = FontWeight.Medium, color = MaterialTheme.colorScheme.onSurfaceVariant,
    modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 4.dp)
)

@Composable
private fun Hint(text: String, warning: Boolean = false, error: Boolean = false) = Text(
    text, fontSize = 10.sp, lineHeight = 14.sp,
    color = when {
        error -> MaterialTheme.colorScheme.error
        warning -> Ej.colors.warning
        else -> MaterialTheme.colorScheme.onSurfaceVariant
    },
    modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 5.dp)
)

@Composable
private fun Input(
    label: String, value: String, onChange: (String) -> Unit, placeholder: String = "",
    enabled: Boolean = true, filter: (String) -> String = { it.take(FIELD_MAX) }
) {
    OutlinedTextField(value, { onChange(filter(it)) }, Modifier.fillMaxWidth(), enabled = enabled, singleLine = true,
        label = { Text(label, fontSize = 11.sp) }, placeholder = { if (placeholder.isNotEmpty()) Text(placeholder, fontSize = 11.sp) },
        textStyle = MONO)
}

@Composable
private fun Toggle(label: String, on: Boolean, enabled: Boolean = true, onChange: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth().clickable(enabled = enabled) { onChange(!on) }.padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Text(label, fontSize = 12.sp, modifier = Modifier.weight(1f),
            color = if (enabled) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurfaceVariant)
        Switch(on, onChange, enabled = enabled)
    }
}

@Composable
private fun Run(
    label: String, busy: Boolean, enabled: Boolean = true,
    modifier: Modifier = Modifier.fillMaxWidth(), onClick: () -> Unit
) {
    Button(onClick, modifier, enabled = enabled && !busy) {
        if (busy) {
            CircularProgressIndicator(Modifier.size(14.dp), strokeWidth = 2.dp, color = MaterialTheme.colorScheme.onPrimary)
            Text("RUNNING", fontSize = 11.sp, modifier = Modifier.padding(start = 8.dp))
        } else Text(label, fontSize = 11.sp, fontWeight = FontWeight.Medium)
    }
}

@Composable
private fun FactsCard(title: String, note: String = "", facts: List<Pair<String, String>>, warning: String? = null) {
    InfoCard(title, note) {
        facts.forEach { (k, v) -> FactRow(k, v) }
        if (warning != null) Hint(warning, error = true)
    }
}

@Composable
private fun InfoCard(title: String, note: String = "", content: @Composable ColumnScope.() -> Unit) {
    Surface(color = MaterialTheme.colorScheme.surfaceContainer, shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 6.dp)) {
        Column(Modifier.padding(bottom = 4.dp)) {
            Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 2.dp),
                verticalAlignment = Alignment.CenterVertically) {
                Text(title, fontSize = 12.sp, fontWeight = FontWeight.Medium, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.weight(1f))
                if (note.isNotEmpty()) Text(note, fontSize = 9.sp, fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(start = 8.dp))
            }
            content()
        }
    }
}

@Composable
private fun ErrorCard(message: String) {
    Surface(color = MaterialTheme.colorScheme.error.copy(alpha = 0.10f), shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 6.dp)) {
        Text("FAILED · $message", fontSize = 10.5.sp, lineHeight = 15.sp, fontFamily = FontFamily.Monospace,
            color = MaterialTheme.colorScheme.error, modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp))
    }
}

/* ---------------------------------------------------------------- plumbing */

/** Runs one JNI call on IO, then publishes the parsed report or the native error. */
private fun CoroutineScope.runJson(
    tool: Tool, what: String,
    parse: (String?, String) -> Pair<JSONObject?, String?> = ::jsonOrError,
    work: () -> String
) {
    if (tool.busy) return
    tool.busy = true; tool.error = null; tool.result = null
    launch {
        try {
            val (json, err) = withContext(Dispatchers.IO) {
                val raw = runCatching(work).getOrElse { t -> "-1\t${t.javaClass.simpleName}: ${t.message ?: "call failed"}" }
                runCatching { parse(raw, what) }
                    .getOrElse { t -> Pair<JSONObject?, String?>(null, t.message ?: "$what failed") }
            }
            if (json != null) tool.result = json else tool.error = err ?: "$what failed"
        } finally { tool.busy = false }
    }
}

/** hashFile is the one call with a plain-text success: "md5=... sha1=...", errors stay "-1<TAB>detail". */
private fun hashJson(raw: String?, what: String): Pair<JSONObject?, String?> {
    val (ok, err) = jsonOrError(raw, what)
    if (ok != null) return ok to null
    val text = raw?.trim().orEmpty()
    if (text.isEmpty() || text.startsWith("-1") || text.startsWith("{")) return null to err
    val json = JSONObject()
    text.split(' ').forEach { token ->
        val at = token.indexOf('=')
        if (at > 0) json.put(token.substring(0, at), token.substring(at + 1))
    }
    return if (json.length() > 0) json to null else null to "the hash reply contained no digest"
}

private fun jsonOrError(raw: String?, what: String): Pair<JSONObject?, String?> {
    val text = raw?.trim().orEmpty()
    if (text.isEmpty()) return null to "no data from native core"
    if (text == "-1" || text.startsWith("-1\t")) {
        val detail = text.substringAfter('\t', "").replace('\n', ' ').replace('\r', ' ').trim()
        return null to detail.ifBlank { "$what unavailable" }.take(300)
    }
    val json = runCatching { JSONObject(text) }.getOrNull() ?: return null to "malformed $what JSON"
    val status = json.optInt("status", -1)
    if (status != 0) return null to json.str("error").ifBlank { "$what failed (status $status)" }.take(300)
    return json to null
}

private fun JSONObject.str(key: String): String = optString(key, "").trim().takeUnless { it == "null" }.orEmpty()
private fun JSONObject.arr(key: String): JSONArray = optJSONArray(key) ?: JSONArray()
private fun digits(v: String) = v.filter { it.isDigit() }.take(18)
private fun signed(v: String) = v.filter { it.isDigit() || it == '-' }.take(11)
private fun octal(v: String) = v.filter { it in '0'..'7' }.take(4)
private fun pct(part: Long, total: Long) = if (total <= 0L) "—" else String.format(Locale.US, "%.1f%%", part * 100.0 / total)
