package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.json.JSONObject
import java.net.Inet4Address
import java.net.NetworkInterface

/** ftp_status answer; fields absent from a plain-text answer stay empty. */
private data class FtpStatus(
    val running: Boolean = false, val root: String = "", val port: Int = 0,
    val url: String = "", val error: String = ""
)

private fun JSONObject.str(key: String): String =
    optString(key, "").trim().takeUnless { it == "null" }.orEmpty()

private fun nativeCallFailure(t: Throwable) =
    "-1\t${t.javaClass.simpleName}: ${t.message ?: "call failed"}"

/** Start/stop failures are shown byte for byte; success is "", never an error. */
private fun nativeFtpError(raw: String): String {
    val t = raw.trim()
    if (t.startsWith("-1")) return t
    val json = runCatching { JSONObject(t) }.getOrNull() ?: return ""
    val status = json.opt("status")
    val failed = when {
        status is Number -> status.toInt() != 0
        status is Boolean -> status
        status is String -> status.equals("error", true) || status.equals("failed", true)
        else -> false
    }
    return if (failed && (json.has("error") || json.has("detail")) ||
        json.str("error").isNotEmpty()) t else ""
}
private fun parseFtpStatus(raw: String?): FtpStatus {
    val text = raw?.trim().orEmpty()
    if (text.isEmpty()) return FtpStatus(error = "the native core returned no status")
    nativeFtpError(text).takeIf { it.isNotEmpty() }?.let { return FtpStatus(error = it) }
    val json = runCatching { JSONObject(text) }.getOrNull() ?: return FtpStatus(
        running = text.startsWith("1") || text.contains("running", true) ||
            text.contains("listening", true),
        url = text.takeIf { it.startsWith("ftp://") }.orEmpty())
    val state = json.optString("status", json.optString("state", "")).lowercase()
    val running = when {
        json.has("running") -> json.optBoolean("running", false) || json.optInt("running", 0) == 1
        json.has("active") -> json.optBoolean("active", false)
        else -> state in setOf("running", "listening", "started", "success", "ok", "0")
    }
    val port = json.optInt("port", 0).takeIf { it > 0 } ?: json.optString("port").toIntOrNull() ?: 0
    return FtpStatus(running, json.str("root"), port, json.str("url"))
}
/** Clients need the LAN address, not 127.0.0.1 / 0.0.0.0 from the listener. */
private fun lanIpv4(): String = runCatching {
    NetworkInterface.getNetworkInterfaces().toList().filter { it.isUp && !it.isLoopback }
        .flatMap { it.inetAddresses.toList() }.filterIsInstance<Inet4Address>()
        .firstOrNull { !it.isLoopbackAddress && it.isSiteLocalAddress }?.hostAddress
}.getOrNull().orEmpty()

private fun displayUrl(status: FtpStatus, ip: String, port: Int): String {
    val native = status.url
    if (native.isNotBlank() && !native.contains("127.0.0.1") && !native.contains("0.0.0.0")) return native
    return if (ip.isNotBlank()) "ftp://$ip:$port/" else "ftp://<device-ip>:$port/"
}
/** MT-style LAN FTP share: one directory, optional login, no TLS. */
@Composable
fun FtpScreen(onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val home = remember { Native.homePath() }
    var root by remember { mutableStateOf(home) }
    var portText by remember { mutableStateOf("2121") }
    var user by remember { mutableStateOf("") }
    var pass by remember { mutableStateOf("") }
    var readOnly by remember { mutableStateOf(false) }
    var status by remember { mutableStateOf(FtpStatus()) }
    var error by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    var ip by remember { mutableStateOf("") }
    val running = status.running
    val port = status.port.takeIf { it > 0 }
        ?: portText.trim().toIntOrNull()?.takeIf { it > 0 } ?: 2121
    val url = displayUrl(status, ip, port)

    fun control(start: Boolean) = scope.launch {
        val p = portText.trim().toIntOrNull()
        if (start && (p == null || p !in 0..65535)) {
            error = "Port must be a number from 0 to 65535 (0 picks a free port)."
            return@launch
        }
        busy = true
        error = ""
        val raw = withContext(Dispatchers.IO) {
            runCatching {
                if (start) Native.ftpStart(root.trim(), p ?: 2121,
                    user.trim().ifBlank { null }, pass.ifBlank { null }, readOnly)
                else Native.ftpStop()
            }.getOrElse(::nativeCallFailure)
        }
        val failed = nativeFtpError(raw)
        if (failed.isNotEmpty()) error = failed
        else {
            val fresh = withContext(Dispatchers.IO) {
                runCatching { Native.ftpStatus() }.getOrElse(::nativeCallFailure)
            }
            status = parseFtpStatus(fresh).also {
                if (it.error.isNotEmpty()) error = it.error
                if (it.running && it.root.isNotBlank()) root = it.root
            }
        }
        busy = false
    }

    LaunchedEffect(Unit) {
        while (true) {
            val raw = withContext(Dispatchers.IO) {
                runCatching { Native.ftpStatus() }.getOrElse(::nativeCallFailure)
            }
            if (!busy) {
                val parsed = parseFtpStatus(raw)
                status = parsed
                if (parsed.running && parsed.root.isNotBlank()) root = parsed.root
                if (parsed.error.isNotEmpty()) error = parsed.error
            }
            if (ip.isEmpty()) ip = withContext(Dispatchers.IO) { lanIpv4() }
            delay(2000)
        }
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.surface).safeDrawingPadding()) {
        Surface(color = MaterialTheme.colorScheme.surface) {
            EjTopBar(
                title = "FTP Server",
                subtitle = if (running) "sharing on port $port" else "LAN file sharing",
                leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
            )
        }
        if (busy) LinearProgressIndicator(Modifier.fillMaxWidth())
        else HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
        Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(vertical = 6.dp)) {
            FtpCard("Server") {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    FtpBadge(running, error.isNotEmpty())
                    Text(if (running) "Listening on port $port" else "Stopped", fontSize = 13.sp,
                        color = MaterialTheme.colorScheme.onSurface, modifier = Modifier.padding(start = 8.dp))
                }
                Text("URL", fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 10.dp))
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    SelectionContainer(Modifier.weight(1f)) {
                        Text(url, fontSize = 12.sp, fontFamily = FontFamily.Monospace,
                            color = if (running) MaterialTheme.colorScheme.onSurface
                            else MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                    TextButton(enabled = !url.contains("<device-ip>"),
                        onClick = { copyText(context, url) }) { Text("COPY", fontSize = 11.sp) }
                }
                Row(Modifier.fillMaxWidth().padding(top = 8.dp),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(onClick = { control(true) }, enabled = !running && !busy,
                        modifier = Modifier.weight(1f)) { Text("START") }
                    OutlinedButton(onClick = { control(false) }, enabled = running && !busy,
                        modifier = Modifier.weight(1f)) { Text("STOP") }
                }
            }
            if (error.isNotEmpty()) FtpErrorCard(error) { error = "" }
            FtpCard("Share settings") {
                FtpField(root, { root = it }, "Folder to serve", enabled = !running)
                Text("Default: $home · only files below this folder are served", fontSize = 10.sp,
                    color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.padding(top = 2.dp))
                Row(Modifier.fillMaxWidth().padding(top = 8.dp),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    FtpField(portText, { portText = it.filter(Char::isDigit) }, "Port",
                        enabled = !running, number = true, modifier = Modifier.weight(0.36f))
                    FtpField(user, { user = it }, "User (optional)",
                        enabled = !running, mono = false, modifier = Modifier.weight(0.64f))
                }
                Text("0 picks a free port · anonymous login when User is blank", fontSize = 10.sp,
                    color = MaterialTheme.colorScheme.onSurfaceVariant)
                FtpField(pass, { pass = it }, "Password (optional)", enabled = !running, password = true)
                Row(Modifier.fillMaxWidth().clickable(enabled = !running) { readOnly = !readOnly }
                    .padding(top = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text("Read-only", fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurface)
                        Text("Refuse uploads, deletes, renames and new folders", fontSize = 10.sp,
                            color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                    Switch(checked = readOnly, onCheckedChange = { readOnly = it }, enabled = !running)
                }
                if (running) Text("Stop the server to change these settings.", fontSize = 10.sp,
                    color = Ej.colors.warning, modifier = Modifier.padding(top = 6.dp))
            }
            FtpNotesCard()
        }
    }
}
@Composable
private fun FtpBadge(running: Boolean, hasError: Boolean) {
    val color = when {
        hasError -> MaterialTheme.colorScheme.error
        running -> Ej.colors.success
        else -> MaterialTheme.colorScheme.onSurfaceVariant
    }
    Surface(color = color.copy(alpha = 0.16f), shape = RoundedCornerShape(5.dp)) {
        Text(when { hasError -> "ERROR"; running -> "RUNNING"; else -> "STOPPED" },
            fontSize = 10.sp, fontWeight = FontWeight.Bold, color = color,
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp))
    }
}
@Composable
private fun FtpCard(title: String, content: @Composable ColumnScope.() -> Unit) {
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
private fun FtpField(
    value: String, onChange: (String) -> Unit, label: String, enabled: Boolean = true,
    mono: Boolean = true, number: Boolean = false, password: Boolean = false,
    modifier: Modifier = Modifier
) {
    OutlinedTextField(
        value = value, onValueChange = onChange, label = { Text(label) },
        singleLine = true, enabled = enabled, modifier = modifier.fillMaxWidth(),
        textStyle = MaterialTheme.typography.bodyMedium.copy(
            fontFamily = if (mono) FontFamily.Monospace else FontFamily.Default, fontSize = 12.sp),
        keyboardOptions = KeyboardOptions(
            keyboardType = if (number) KeyboardType.Number else KeyboardType.Text),
        visualTransformation = if (password) PasswordVisualTransformation() else VisualTransformation.None
    )
}
@Composable
private fun FtpNotesCard() {
    FtpCard("About this server") {
        Text(
            "• Plain FTP only — no TLS/FTPS, no encryption: credentials and files cross the LAN " +
                "in clear text. Use only on a trusted network.\n" +
                "• Connect from the same Wi-Fi/hotspot; use this device's IPv4 address if the link " +
                "shows a placeholder.\n" +
                "• The server runs in this app process, not a foreground service: it stops when " +
                "Android kills the process or you press STOP.\n" +
                "• Read-only refuses STOR, DELE, RNFR/RNTO, MKD and RMD.",
            fontSize = 10.sp, lineHeight = 15.sp, color = MaterialTheme.colorScheme.onSurfaceVariant
        )
    }
}
@Composable
private fun FtpErrorCard(raw: String, onDismiss: () -> Unit) {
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
