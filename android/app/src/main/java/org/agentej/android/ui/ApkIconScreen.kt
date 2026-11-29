package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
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
import org.json.JSONObject

/** One "entry<TAB>config<TAB>is_icon" row from apkIconList. */
private data class IconRow(val entry: String, val config: String, val raster: Boolean)

private data class IconResult(val replaced: Int, val output: String, val signed: Boolean)

private data class IconOutcome(val result: IconResult? = null, val error: String = "")

private fun jsonStr(o: JSONObject, key: String): String =
    o.optString(key, "").trim().takeUnless { it == "null" }.orEmpty()

private fun parseIconRows(lines: List<String>): List<IconRow> = lines.mapNotNull { line ->
    val p = line.split('\t')
    if (p.size < 3 || p[0].isBlank()) null
    else IconRow(p[0], p.getOrElse(1) { "" }, p[2] == "1")
}

/** JSON from the C tool, plain "rc<TAB>detail", or a raw error — all shown verbatim on failure. */
private fun parseIconResult(
    raw: String, fallbackOut: String, fallbackCount: Int, fallbackSigned: Boolean
): IconOutcome {
    val t = raw.trim()
    if (t.isEmpty()) return IconOutcome(error = "the native core returned no result")
    val json = runCatching { JSONObject(t) }.getOrNull()
    if (json != null) {
        val status = json.opt("status")
        val failed = when {
            status is Number -> status.toInt() != 0
            status is Boolean -> status
            status is String -> status.equals("error", true) || status.equals("failed", true) || status == "1"
            else -> false
        }
        if (failed || (jsonStr(json, "error").isNotEmpty() && !json.has("replaced")))
            return IconOutcome(error = t)
        val n = json.optInt("replaced", -1)
        val out = jsonStr(json, "output").ifBlank { jsonStr(json, "out") }.ifBlank { fallbackOut }
        return IconOutcome(IconResult(if (n >= 0) n else fallbackCount, out,
            json.optBoolean("signed", fallbackSigned)))
    }
    val rc = t.substringBefore('\t').toIntOrNull()
    if (t.startsWith("-") || (rc != null && rc != 0)) return IconOutcome(error = t)
    val count = Regex("""replaced[=: ]+(\d+)""", RegexOption.IGNORE_CASE)
        .find(t)?.groupValues?.getOrNull(1)?.toIntOrNull() ?: fallbackCount
    val out = t.split('\t').firstOrNull { it.startsWith("out=") || it.startsWith("output=") }
        ?.substringAfter('=')?.ifBlank { null } ?: fallbackOut
    return IconOutcome(IconResult(count, out, fallbackSigned))
}

/** MT-style manifest icon replacement: raster entries only, ZIP rebuilt, old signatures gone. */
@Composable
fun ApkIconScreen(initialApk: String = "", onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var apk by remember { mutableStateOf(initialApk) }
    var png by remember { mutableStateOf("") }
    var entry by remember { mutableStateOf("") }
    var out by remember { mutableStateOf("") }
    var key by remember { mutableStateOf("") }
    var cert by remember { mutableStateOf("") }
    var rows by remember { mutableStateOf<List<IconRow>>(emptyList()) }
    var listed by remember { mutableStateOf(false) }
    var result by remember { mutableStateOf<IconResult?>(null) }
    var error by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }

    fun listIcons() = scope.launch {
        val path = apk.trim()
        if (path.isEmpty()) {
            error = "Enter an APK path first."
            return@launch
        }
        busy = true
        error = ""
        result = null
        val attempt = withContext(Dispatchers.IO) {
            runCatching { Native.apkIconList(path)?.toList() }
        }
        val lines = attempt.getOrNull()
        rows = lines?.let(::parseIconRows).orEmpty()
        listed = true
        if (lines == null) error = attempt.exceptionOrNull()?.let {
            "Native icon listing failed: ${it.javaClass.simpleName}: ${it.message}"
        } ?: "Native icon listing failed: the APK or its manifest is unreadable."
        else if (lines.isEmpty()) error = "No manifest icon entries were found in this APK."
        busy = false
    }

    fun replace() = scope.launch {
        val apkPath = apk.trim()
        val image = png.trim()
        if (apkPath.isEmpty() || image.isEmpty()) {
            error = if (apkPath.isEmpty()) "Enter an APK path first." else "Enter a PNG or WebP path first."
            return@launch
        }
        busy = true
        error = ""
        result = null
        var outPath = out.trim()
        if (outPath.isEmpty()) outPath = withContext(Dispatchers.IO) {
            val name = apkPath.trimEnd('/').substringAfterLast('/').substringBeforeLast('.')
                .ifEmpty { "app" }
            Outputs.beside(apkPath, "${name}_icon.apk")
        }
        if (out.isBlank()) out = outPath
        val raw = withContext(Dispatchers.IO) {
            runCatching {
                Native.apkIconReplace(apkPath, image, entry.trim().ifBlank { null }, outPath,
                    key.trim().ifBlank { null }, cert.trim().ifBlank { null })
            }.getOrElse { "-1\t${it.javaClass.simpleName}: ${it.message ?: "call failed"}" }
        }
        val fallbackCount = if (entry.isNotBlank()) 1 else rows.count { it.raster }
        val parsed = parseIconResult(raw, outPath, fallbackCount, key.isNotBlank())
        if (parsed.error.isNotEmpty()) error = parsed.error else result = parsed.result
        busy = false
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.surface).safeDrawingPadding()) {
        Surface(color = MaterialTheme.colorScheme.surface) {
            EjTopBar(
                title = "APK Icon",
                subtitle = if (busy) "working…" else "Launcher icon replacement",
                leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
            ) {
                TextButton(enabled = !busy, onClick = { listIcons() }) { Text("LIST", fontSize = 12.sp) }
            }
        }
        if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
        else HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
        Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(vertical = 6.dp)) {
            IconCard("Replacement") {
                IconField(apk, { apk = it }, "APK path")
                Text("LIST resolves android:icon through resources.arsc to its raster files.",
                    fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 2.dp))
                IconField(png, { png = it }, "PNG or WebP path")
                Text("Image bytes are written as-is: no resize, transcode or re-compress.",
                    fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 2.dp))
                IconField(entry, { entry = it }, "Entry override (optional)")
                Text("Blank replaces every raster icon of the manifest resource. Adaptive XML " +
                    "icons are never rewritten.",
                    fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 2.dp))
                IconField(out, { out = it }, "Output APK (blank = beside input)")
            }
            if (listed) IconEntriesCard(rows, entry) { picked -> entry = picked }
            IconCard("Signing (optional)") {
                IconField(key, { key = it }, "Key path")
                IconField(cert, { cert = it }, "Certificate path (optional)")
                Text("Blank key = unsigned output. Old v1/v2/v3 signatures are removed first; " +
                    "with a key the new APK is signed again.",
                    fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 2.dp))
            }
            Button(
                onClick = { replace() }, enabled = !busy,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 8.dp)
            ) { Text("REPLACE ICON") }
            result?.let { r -> IconResultCard(r) { copyText(context, r.output) } }
            if (error.isNotEmpty()) IconErrorCard(error) { error = "" }
            IconNotesCard()
        }
    }
}

@Composable
private fun IconEntriesCard(rows: List<IconRow>, selected: String, onPick: (String) -> Unit) {
    IconCard("Manifest icon entries · ${rows.count { it.raster }} raster / ${rows.size} total") {
        if (rows.isEmpty()) {
            Text("The manifest has no icon resource, or its entries are not in this APK.",
                fontSize = 11.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        rows.forEach { row ->
            val active = row.entry == selected
            Row(Modifier.fillMaxWidth().background(if (active) Ej.colors.selection else Color.Transparent)
                .clickable(enabled = row.raster) { onPick(row.entry) }.padding(vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f).padding(end = 8.dp)) {
                    Text(row.entry, fontSize = 10.sp, fontFamily = FontFamily.Monospace,
                        color = if (row.raster) MaterialTheme.colorScheme.onSurface
                        else MaterialTheme.colorScheme.onSurfaceVariant,
                        maxLines = 2, overflow = TextOverflow.Ellipsis)
                    Text(row.config.ifBlank { "default" }, fontSize = 9.sp,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                val color = if (row.raster) Ej.colors.success else MaterialTheme.colorScheme.onSurfaceVariant
                Surface(color = color.copy(alpha = 0.14f), shape = RoundedCornerShape(4.dp)) {
                    Text(if (row.raster) "RASTER" else "XML", fontSize = 9.sp, color = color,
                        modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp))
                }
            }
        }
        Text("Tap a raster row to target only that entry. is_icon=0 marks an adaptive XML, " +
            "listed but not replaceable.",
            fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(top = 4.dp))
    }
}

@Composable
private fun IconResultCard(r: IconResult, onCopy: () -> Unit) {
    IconCard("Replacement complete") {
        FactRow("Icons replaced", r.replaced.toString())
        FactRow("Output APK", r.output)
        FactRow("Signature", if (r.signed) "re-signed with the supplied key" else "removed · output is unsigned")
        TextButton(onClick = onCopy, modifier = Modifier.align(Alignment.End)) {
            Text("COPY PATH", fontSize = 10.sp)
        }
    }
}

@Composable
private fun IconCard(title: String, content: @Composable ColumnScope.() -> Unit) {
    Surface(color = MaterialTheme.colorScheme.surfaceContainer, shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 5.dp)) {
        Column(Modifier.padding(horizontal = 14.dp, vertical = 12.dp)) {
            Text(title, fontSize = 12.sp, fontWeight = FontWeight.Medium,
                color = MaterialTheme.colorScheme.onSurfaceVariant)
            Column(Modifier.padding(top = 8.dp), content = content)
        }
    }
}

@Composable
private fun IconField(value: String, onChange: (String) -> Unit, label: String) {
    OutlinedTextField(
        value = value, onValueChange = onChange, label = { Text(label) },
        singleLine = true, modifier = Modifier.fillMaxWidth(),
        textStyle = MaterialTheme.typography.bodyMedium.copy(
            fontFamily = FontFamily.Monospace, fontSize = 12.sp)
    )
}

@Composable
private fun IconNotesCard() {
    IconCard("Limits") {
        Text(
            "• Adaptive icons: an XML (mipmap-anydpi-v26) selected by android:icon is listed " +
                "but never rewritten; android:roundIcon is not followed.\n" +
                "• PNG/WebP bytes are copied as-is; density buckets keep their file names.\n" +
                "• All old signatures are removed. Without a key the output is unsigned and " +
                "Android will refuse to install it until you sign.\n" +
                "• Output defaults to <name>_icon.apk beside the APK, or EJ/output when that " +
                "folder is read-only.",
            fontSize = 10.sp, lineHeight = 15.sp, color = MaterialTheme.colorScheme.onSurfaceVariant
        )
    }
}

@Composable
private fun IconErrorCard(raw: String, onDismiss: () -> Unit) {
    Surface(color = MaterialTheme.colorScheme.error.copy(alpha = 0.10f),
        shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 5.dp)) {
        Column(Modifier.padding(horizontal = 14.dp, vertical = 8.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("NATIVE ERROR", fontSize = 10.sp, fontWeight = FontWeight.Bold,
                    color = MaterialTheme.colorScheme.error, modifier = Modifier.weight(1f))
                TextButton(onClick = onDismiss) { Text("DISMISS", fontSize = 10.sp) }
            }
            SelectionContainer {
                Text(raw, fontSize = 11.sp, lineHeight = 15.sp, fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurface)
            }
        }
    }
}
