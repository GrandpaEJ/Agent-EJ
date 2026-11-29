package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.agentej.android.Util
import kotlin.concurrent.thread

/** "type\tsize\tname"; type is d (directory), l (link) or f (file), size -1 when unknown. */
private data class FtpClientRow(val type: Char, val size: Long, val name: String) {
    val isDir get() = type == 'd'
    val isLink get() = type == 'l'
}

/** Serializes use and close. Close records the current generation without taking the lock;
 *  a connect bumps it before dialing, so a close during connect discards the new socket and a
 *  stale close cannot kill a newer session. */
private class FtpClientSession {
    private val lock = Any()
    private var handle = 0L
    @Volatile private var generation = 0L
    @Volatile private var closeGen = 0L
    @Volatile private var dead = false

    fun open(host: String, port: Int, user: String?, pass: String?): Boolean = synchronized(lock) {
        if (dead) {
            false
        } else {
            closeLocked()
            val gen = ++generation
            val h = Native.ftpConnect(host, port, user, pass)
            if (dead || closeGen >= gen) {
                if (h != 0L) Native.ftpClose(h)
                false
            } else {
                handle = h
                h != 0L
            }
        }
    }
    fun <T> use(block: (Long) -> T): T? = synchronized(lock) {
        handle.takeIf { it != 0L }?.let(block)
    }
    /** [final] is for onDispose: a connect that has not started yet must not dial afterwards. */
    fun close(final: Boolean = false) {
        if (final) dead = true
        val gen = generation
        closeGen = gen
        thread(isDaemon = true, name = "ej-ftp-close") {
            synchronized(lock) { if (generation == gen) closeLocked() }
        }
    }
    private fun closeLocked() {
        if (handle != 0L) { Native.ftpClose(handle); handle = 0L }
    }
}

private class FtpClientForm {
    var host by mutableStateOf("")
    var port by mutableStateOf("21")
    var user by mutableStateOf("")
    var pass by mutableStateOf("")
    var pwd by mutableStateOf("")
    var path by mutableStateOf("")
    var rows by mutableStateOf(emptyList<FtpClientRow>())
    var listed by mutableStateOf(false)
    var selected by mutableStateOf("")
    var downloadRemote by mutableStateOf("")
    var localPath by mutableStateOf("")
    var uploadLocal by mutableStateOf("")
    var uploadName by mutableStateOf("")
    var renameTo by mutableStateOf("")
    var newDir by mutableStateOf("")
}

private fun parseFtpClientRow(line: String): FtpClientRow? {
    val p = line.split('\t', limit = 3)
    val name = p.getOrNull(2) ?: return null
    if (name.isEmpty() || name == "." || name == "..") return null
    return FtpClientRow(p[0].firstOrNull() ?: 'f', p[1].toLongOrNull() ?: -1L, name)
}

private fun joinRemote(base: String, name: String): String {
    if (name.startsWith("/")) return name
    val b = base.trimEnd('/')
    return if (b.isEmpty()) "/$name" else "$b/$name"
}

private fun parentRemote(path: String): String {
    val p = path.trimEnd('/')
    if (p.isEmpty()) return "/"
    val slash = p.lastIndexOf('/')
    return if (slash <= 0) "/" else p.substring(0, slash)
}

/** Native exception text is the server/OS reason; show it verbatim. */
private fun failed(t: Throwable): String = t.message?.takeIf { it.isNotBlank() } ?: t.javaClass.simpleName

/** Manual-path FTP client: plaintext, passive only, one current directory at a time. */
@Composable
fun FtpClientScreen(onBack: () -> Unit) {
    val cs = MaterialTheme.colorScheme
    val scope = rememberCoroutineScope()
    val session = remember { FtpClientSession() }
    val f = remember { FtpClientForm() }
    var connected by remember { mutableStateOf(false) }
    var busy by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf("") }
    var status by remember { mutableStateOf("not connected") }
    var confirmDelete by remember { mutableStateOf(false) }

    DisposableEffect(Unit) { onDispose { session.close(final = true) } }

    fun applyDir(pwd: String, rows: List<FtpClientRow>) {
        f.pwd = pwd; f.path = pwd; f.rows = rows; f.listed = true
        f.selected = ""; f.downloadRemote = ""; f.renameTo = ""; f.newDir = ""
    }

    suspend fun readDir(): Pair<String, List<FtpClientRow>> = withContext(Dispatchers.IO) {
        session.use { h ->
            val raw = Native.ftpPwd(h)
            if (raw.startsWith("-1\t")) error(raw.substring(3).ifBlank { raw })
            val pwd = raw.trim().ifEmpty { "/" }
            val rows = Native.ftpList(h, null)?.mapNotNull(::parseFtpClientRow)
                ?: error("native listing returned null")
            pwd to rows
        } ?: error("not connected")
    }

    /** One native call, then (optionally) reload pwd + listing. A null [op] only refreshes. */
    fun exec(label: String, reload: Boolean = true, op: ((Long) -> String)? = null) = scope.launch {
        if (!connected) { error = "Not connected. Press CONNECT first."; return@launch }
        busy = true; error = ""
        val raw = withContext(Dispatchers.IO) {
            runCatching { session.use { h -> op?.invoke(h) ?: "0\tok" } ?: "-1\tnot connected" }
                .getOrElse { "-1\t${failed(it)}" }
        }
        val rc = Util.parseRc(raw)
        if (!rc.ok) {
            error = rc.detail.ifBlank { raw }; status = "$label failed"; busy = false; return@launch
        }
        status = rc.detail.ifBlank { "$label ok" }
        if (reload) runCatching { readDir() }
            .onSuccess { (pwd, rows) -> applyDir(pwd, rows); status = pwd }
            .onFailure { error = failed(it); status = "$label ok, refresh failed" }
        busy = false
    }

    fun connect() = scope.launch {
        val host = f.host.trim()
        val port = f.port.trim().toIntOrNull()
        if (host.isEmpty()) { error = "Enter the server host or IP address."; return@launch }
        if (port == null || port !in 1..65535) {
            error = "Port must be a number from 1 to 65535 (FTP default 21)."; return@launch
        }
        busy = true; error = ""; status = "connecting…"
        val user = f.user.trim().ifBlank { null }
        val pass = f.pass.ifBlank { null }
        val ok = withContext(Dispatchers.IO) {
            runCatching { session.open(host, port, user, pass) }.getOrDefault(false)
        }
        if (!ok) {
            connected = false; busy = false; status = "offline"
            error = "Connect failed: the host is unreachable, port $port is closed, or the server " +
                "rejected the login. ftpConnect reports success/failure only."
            return@launch
        }
        connected = true
        runCatching { readDir() }
            .onSuccess { (pwd, rows) -> applyDir(pwd, rows); status = "connected · ${rows.size} items" }
            .onFailure { error = failed(it); status = "connected, listing failed" }
        busy = false
    }

    fun disconnect() {
        session.close()
        connected = false; busy = false
        f.pwd = ""; f.rows = emptyList(); f.listed = false
        f.selected = ""; f.downloadRemote = ""; f.renameTo = ""; f.newDir = ""
        status = "disconnected"; error = ""
    }

    fun download() {
        val remote = f.downloadRemote.trim(); val local = f.localPath.trim()
        if (remote.isEmpty() || local.isEmpty()) {
            error = "Tap a file to fill the remote path, then enter a local path."; return
        }
        exec("download", reload = false) { h -> Native.ftpDownload(h, remote, local) }
    }

    fun upload() {
        val local = f.uploadLocal.trim()
        val name = f.uploadName.trim().ifBlank { local.substringAfterLast('/') }
        if (local.isEmpty()) { error = "Enter the local file to upload."; return }
        if (name.isEmpty()) { error = "Enter a remote name for the upload."; return }
        val remote = joinRemote(f.pwd, name)
        exec("upload") { h -> Native.ftpUpload(h, local, remote) }
    }

    fun delete() {
        if (f.selected.trim().isEmpty()) { error = "Enter or tap the remote item to delete."; return }
        confirmDelete = true
    }

    fun rename() {
        val from = f.selected.trim(); val to = f.renameTo.trim()
        if (from.isEmpty() || to.isEmpty()) {
            error = "Enter the item to rename and its new name or path."; return
        }
        exec("rename") { h -> Native.ftpRename(h, from, to) }
    }

    fun mkdir() {
        val dir = f.newDir.trim()
        if (dir.isEmpty()) { error = "Enter the new folder name or path."; return }
        exec("mkdir") { h -> Native.ftpMkdir(h, dir) }
    }

    fun pick(row: FtpClientRow) {
        val full = joinRemote(f.pwd, row.name)
        if (row.isDir) { f.path = full; exec("CWD") { h -> Native.ftpCwd(h, full) } }
        else { f.downloadRemote = full; f.selected = full; status = "selected ${row.name}" }
    }

    Column(Modifier.fillMaxSize().background(cs.background).safeDrawingPadding()) {
        Surface(color = cs.surface) {
            EjTopBar(
                title = "FTP Client",
                subtitle = when { busy -> "working…"; connected -> f.pwd.ifBlank { "connected" }; else -> status },
                leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
            ) { if (connected) TextButton(enabled = !busy, onClick = { exec("refresh") }) { Text("REFRESH", fontSize = 11.sp) } }
        }
        if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
        else HorizontalDivider(color = cs.outlineVariant)

        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 24.dp)) {
            item {
                ClientCard("Server") {
                    val badge = when { busy -> Ej.colors.warning; connected -> Ej.colors.success; else -> cs.onSurfaceVariant }
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Surface(color = badge.copy(alpha = 0.16f), shape = RoundedCornerShape(5.dp)) {
                            Text(when { busy -> "BUSY"; connected -> "CONNECTED"; else -> "OFFLINE" },
                                fontSize = 10.sp, fontWeight = FontWeight.Bold, color = badge,
                                modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp))
                        }
                        Text(if (connected) "Connected to ${f.host.trim()}:${f.port.trim()}" else "Offline",
                            fontSize = 12.sp, color = cs.onSurface, modifier = Modifier.padding(start = 8.dp))
                    }
                    Row(Modifier.fillMaxWidth().padding(top = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        ClientField(f.host, { f.host = it }, "Host / IP", enabled = !connected, modifier = Modifier.weight(0.65f))
                        ClientField(f.port, { f.port = it.filter(Char::isDigit).take(5) }, "Port",
                            enabled = !connected, number = true, modifier = Modifier.weight(0.35f))
                    }
                    Row(Modifier.fillMaxWidth().padding(top = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        ClientField(f.user, { f.user = it }, "User (optional)", enabled = !connected, modifier = Modifier.weight(1f))
                        ClientField(f.pass, { f.pass = it }, "Password", enabled = !connected, password = true, modifier = Modifier.weight(1f))
                    }
                    Text("Blank user = anonymous · blank password = none · credentials are not encrypted",
                        fontSize = 10.sp, color = cs.onSurfaceVariant, modifier = Modifier.padding(top = 4.dp))
                    Row(Modifier.fillMaxWidth().padding(top = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Button(onClick = ::connect, enabled = !connected && !busy, modifier = Modifier.weight(1f)) { Text("CONNECT") }
                        OutlinedButton(onClick = ::disconnect, enabled = connected && !busy, modifier = Modifier.weight(1f)) {
                            Text("DISCONNECT")
                        }
                    }
                }
            }
            if (error.isNotEmpty()) item { ClientErrorCard(error) { error = "" } }

            if (!connected) {
                item {
                    Box(Modifier.fillMaxWidth().height(180.dp)) {
                        EmptyState("Not connected",
                            "Enter a host and port, then CONNECT. Plain FTP over the LAN, passive mode only.")
                    }
                }
            } else {
                item {
                    ClientCard("Remote directory") {
                        ClientField(f.path, { f.path = it }, "Remote path", enabled = !busy)
                        Row(Modifier.fillMaxWidth().padding(top = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                            TextButton(enabled = !busy, onClick = {
                                val dir = f.path.trim().ifEmpty { "/" }
                                exec("CWD") { h -> Native.ftpCwd(h, dir) }
                            }) { Text("GO / CWD", fontSize = 11.sp) }
                            TextButton(enabled = !busy, onClick = {
                                val up = parentRemote(f.pwd)
                                exec("UP") { h -> Native.ftpCwd(h, up) }
                            }) { Text("UP", fontSize = 11.sp) }
                            TextButton(enabled = !busy, onClick = { exec("refresh") }) { Text("REFRESH", fontSize = 11.sp) }
                        }
                        SelectionContainer {
                            Text("cwd: ${f.pwd.ifEmpty { "/" }}", fontSize = 11.sp,
                                fontFamily = FontFamily.Monospace, color = cs.onSurfaceVariant)
                        }
                    }
                }
                item {
                    Text("REMOTE FILES" + if (f.listed) " · ${f.rows.size}" else "",
                        fontSize = 10.sp, fontWeight = FontWeight.SemiBold, fontFamily = FontFamily.Monospace,
                        color = cs.onSurfaceVariant,
                        modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 2.dp))
                }
                if (f.rows.isEmpty()) {
                    item {
                        Box(Modifier.fillMaxWidth().height(140.dp)) {
                            EmptyState(if (f.listed) "This folder is empty" else "Not listed yet",
                                if (f.listed) "Use GO / CWD, UP or REFRESH to move around."
                                else "REFRESH reads the current directory.")
                        }
                    }
                } else {
                    items(f.rows) { row ->
                        FtpRowItem(row, !busy, !row.isDir && f.selected == joinRemote(f.pwd, row.name)) { pick(row) }
                    }
                }
                item {
                    ClientCard("Transfer and manage") {
                        ClientField(f.downloadRemote, { f.downloadRemote = it }, "Remote file (download)", enabled = !busy)
                        ClientField(f.localPath, { f.localPath = it }, "Local path (download target)",
                            enabled = !busy, placeholder = "/sdcard/Download/file.bin")
                        TextButton(enabled = !busy, onClick = ::download) { Text("DOWNLOAD", fontSize = 11.sp) }
                        HorizontalDivider(Modifier.padding(vertical = 6.dp), color = cs.outlineVariant)
                        ClientField(f.uploadLocal, { f.uploadLocal = it }, "Local file (upload)", enabled = !busy)
                        ClientField(f.uploadName, { f.uploadName = it }, "Remote name (upload; blank = file name)", enabled = !busy)
                        TextButton(enabled = !busy, onClick = ::upload) { Text("UPLOAD", fontSize = 11.sp) }
                        HorizontalDivider(Modifier.padding(vertical = 6.dp), color = cs.outlineVariant)
                        ClientField(f.selected, { f.selected = it }, "Remote item (tap a file or type a path)", enabled = !busy)
                        Row(Modifier.fillMaxWidth().padding(top = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                            TextButton(enabled = !busy, onClick = ::delete) { Text("DELETE", fontSize = 11.sp, color = cs.error) }
                            Text("asks for confirmation", fontSize = 9.sp, color = cs.onSurfaceVariant)
                        }
                        ClientField(f.renameTo, { f.renameTo = it }, "Rename to (name or path)", enabled = !busy)
                        TextButton(enabled = !busy, onClick = ::rename) { Text("RENAME", fontSize = 11.sp) }
                        ClientField(f.newDir, { f.newDir = it }, "New folder (name or path)", enabled = !busy)
                        TextButton(enabled = !busy, onClick = ::mkdir) { Text("MKDIR", fontSize = 11.sp) }
                    }
                }
            }
            item {
                ClientCard("Limits") {
                    Text(
                        "• Plain FTP (RFC 959): credentials, commands and file bytes cross the network unencrypted. " +
                            "No TLS/FTPS, no SFTP; use only on a trusted LAN.\n" +
                            "• Passive data connections only (EPSV, then PASV). Active PORT mode is not implemented.\n" +
                            "• The phone must reach the server directly; there is no relay, NAT traversal or SAF picker. " +
                            "Local and remote paths are typed or taken from a tapped row.\n" +
                            "• A download writes a temp file next to the target and renames it only after a 2xx " +
                            "completion and a matching SIZE. An existing local file is replaced.\n" +
                            "• Servers that refuse LIST fall back to NLST, where every entry looks like a file " +
                            "with unknown size.",
                        fontSize = 10.sp, lineHeight = 15.sp, color = cs.onSurfaceVariant)
                }
            }
        }
    }

    if (confirmDelete) {
        val target = f.selected.trim()
        AlertDialog(
            onDismissRequest = { confirmDelete = false },
            title = { Text("Delete remote item?") },
            text = {
                Column {
                    Text("This sends DELE and cannot be undone.", fontSize = 12.sp)
                    SelectionContainer {
                        Text(target, fontSize = 12.sp, fontFamily = FontFamily.Monospace,
                            modifier = Modifier.padding(top = 6.dp))
                    }
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    confirmDelete = false
                    exec("delete") { h -> Native.ftpDelete(h, target) }
                }) { Text("DELETE", color = cs.error) }
            },
            dismissButton = { TextButton(onClick = { confirmDelete = false }) { Text("CANCEL") } }
        )
    }
}

@Composable
private fun FtpRowItem(row: FtpClientRow, enabled: Boolean, selected: Boolean, onClick: () -> Unit) {
    val cs = MaterialTheme.colorScheme
    Row(Modifier.fillMaxWidth()
        .background(if (selected) Ej.colors.selection else Color.Transparent)
        .clickable(enabled = enabled, onClick = onClick)
        .padding(horizontal = 14.dp, vertical = 7.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(if (row.isDir) "DIR" else if (row.isLink) "LNK" else "FILE",
            fontSize = 9.sp, fontWeight = FontWeight.Bold, fontFamily = FontFamily.Monospace,
            color = if (row.isDir) Ej.colors.warning else cs.onSurfaceVariant, modifier = Modifier.width(36.dp))
        Text(row.name, fontSize = 12.sp, fontFamily = FontFamily.Monospace,
            color = if (row.isDir) cs.primary else cs.onSurface,
            maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
        if (!row.isDir) Text(if (row.size < 0) "—" else Util.humanSize(row.size),
            fontSize = 9.sp, fontFamily = FontFamily.Monospace, color = cs.onSurfaceVariant,
            modifier = Modifier.padding(start = 8.dp))
    }
}

@Composable
private fun ClientField(
    value: String, onChange: (String) -> Unit, label: String, enabled: Boolean = true,
    number: Boolean = false, password: Boolean = false, placeholder: String = "", modifier: Modifier = Modifier
) {
    OutlinedTextField(
        value = value, onValueChange = onChange, label = { Text(label) },
        placeholder = if (placeholder.isNotEmpty()) {
            { Text(placeholder, fontSize = 11.sp, fontFamily = FontFamily.Monospace) }
        } else null,
        singleLine = true, enabled = enabled, modifier = modifier.fillMaxWidth(),
        textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace, fontSize = 12.sp),
        keyboardOptions = KeyboardOptions(keyboardType = if (number) KeyboardType.Number else KeyboardType.Text),
        visualTransformation = if (password) PasswordVisualTransformation() else VisualTransformation.None
    )
}

@Composable
private fun ClientCard(title: String, content: @Composable ColumnScope.() -> Unit) {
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
private fun ClientErrorCard(raw: String, onDismiss: () -> Unit) {
    Surface(color = MaterialTheme.colorScheme.error.copy(alpha = 0.10f), shape = RoundedCornerShape(8.dp),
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
