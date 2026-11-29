package org.agentej.android.ui

import android.content.Intent
import android.content.pm.PackageInstaller
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import androidx.compose.foundation.background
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
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalLifecycleOwner
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.agentej.android.SplitInstaller
import org.agentej.android.SplitProgress
import org.agentej.android.SplitSet
import org.agentej.android.Util

private enum class SplitOutcomeKind { PENDING, SUCCESS, FAILURE }

private data class SplitOutcome(val kind: SplitOutcomeKind, val title: String, val detail: String)

/**
 * MT-style split installer: pick a folder or .apks/.xapk, verify that it holds
 * exactly one base + splits, then stream everything into one PackageInstaller
 * session. The system installer owns signature checks and the final prompt.
 */
@Composable
fun SplitInstallScreen(initialPath: String = "", onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val installer = remember(context) { SplitInstaller(context) }
    val main = remember { Handler(Looper.getMainLooper()) }
    val lifecycleOwner = LocalLifecycleOwner.current

    var path by rememberSaveable { mutableStateOf(initialPath) }
    var scanning by remember { mutableStateOf(false) }
    var set by remember { mutableStateOf<SplitSet?>(null) }
    var scanError by remember { mutableStateOf<String?>(null) }
    var copying by remember { mutableStateOf(false) }
    var progress by remember { mutableStateOf<SplitProgress?>(null) }
    var outcome by remember { mutableStateOf<SplitOutcome?>(null) }
    var consumed by remember { mutableStateOf(false) }
    var canInstall by remember {
        mutableStateOf(runCatching { context.packageManager.canRequestPackageInstalls() }.getOrDefault(false))
    }

    val pending = outcome?.kind == SplitOutcomeKind.PENDING
    val busy = scanning || copying || pending

    fun openInstallSettings() {
        val packageUri = Uri.parse("package:${context.packageName}")
        val intents = listOf(
            Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, packageUri),
            Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, packageUri)
        )
        for (intent in intents) {
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            if (runCatching { context.startActivity(intent) }.isSuccess) return
        }
        outcome = SplitOutcome(
            SplitOutcomeKind.FAILURE, "Can't open install settings",
            "This device exposes no unknown-apps settings screen. Enable 'Install unknown apps' for EJ Manager manually."
        )
    }

    DisposableEffect(installer) {
        installer.register { status ->
            when (status.code) {
                PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                    outcome = SplitOutcome(
                        SplitOutcomeKind.PENDING, "Waiting for system confirmation",
                        status.message?.takeIf { it.isNotBlank() }
                            ?: "PackageInstaller returned STATUS_PENDING_USER_ACTION. Confirm the prompt to finish."
                    )
                    val launch = status.pendingIntent
                    if (launch == null) {
                        installer.abandon(status.sessionId)
                        outcome = SplitOutcome(
                            SplitOutcomeKind.FAILURE, "Installer action missing",
                            "STATUS_PENDING_USER_ACTION arrived without EXTRA_INTENT, so no confirmation screen can be opened. The session was abandoned."
                        )
                    } else {
                        val opened = runCatching {
                            context.startActivity(launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                        }
                        opened.onFailure {
                            installer.abandon(status.sessionId)
                            outcome = SplitOutcome(
                                SplitOutcomeKind.FAILURE, "Can't open the system installer",
                                (it.message ?: it.javaClass.simpleName) + " The session was abandoned."
                            )
                        }
                    }
                }
                PackageInstaller.STATUS_SUCCESS -> {
                    val s = set
                    val target = if (s != null) "${s.label} (${s.packageName})" else "The package"
                    outcome = SplitOutcome(
                        SplitOutcomeKind.SUCCESS, "Installed — STATUS_SUCCESS",
                        "$target is installed. PackageInstaller confirmed status 0" +
                            (if (status.sessionId >= 0) " for session ${status.sessionId}." else ".")
                    )
                }
                else -> {
                    installer.abandon(status.sessionId)
                    outcome = SplitOutcome(
                        SplitOutcomeKind.FAILURE, "Install failed — ${status.label}",
                        status.message?.takeIf { it.isNotBlank() }
                            ?: "PackageInstaller returned no message. The APKs may differ in signer, package or version, or the session was blocked (code ${status.code})."
                    )
                }
            }
        }
        onDispose {
            main.removeCallbacksAndMessages(null)
            set?.tempDir?.let { runCatching { Native.deletePath(it) } }
            installer.close()
        }
    }

    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                canInstall = runCatching { context.packageManager.canRequestPackageInstalls() }.getOrDefault(false)
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    fun scanNow() {
        val input = path.trim()
        if (scanning || copying || outcome?.kind == SplitOutcomeKind.PENDING || input.isEmpty()) return
        val old = set
        installer.forgetSession()
        set = null
        scanError = null
        outcome = null
        progress = null
        consumed = false
        scanning = true
        scope.launch {
            val result = withContext(Dispatchers.IO) {
                old?.tempDir?.let { runCatching { Native.deletePath(it) } }
                runCatching { installer.scan(input) }
            }
            scanning = false
            result.onSuccess {
                set = it
                path = input
            }.onFailure {
                scanError = it.message ?: it.javaClass.simpleName
            }
        }
    }

    fun installNow() {
        val s = set ?: return
        if (scanning || copying || outcome?.kind == SplitOutcomeKind.PENDING || consumed) return
        if (!canInstall) {
            openInstallSettings()
            return
        }
        outcome = null
        progress = SplitProgress(0, s.apks.size, 0, s.totalBytes, s.base.name)
        copying = true
        scope.launch {
            try {
                installer.install(s) { update -> main.post { if (copying) progress = update } }
                s.tempDir?.let { withContext(Dispatchers.IO) { runCatching { Native.deletePath(it) } } }
                if (s.tempDir != null) {
                    set = s.copy(tempDir = null)
                    consumed = true
                }
                if (outcome == null) {
                    outcome = SplitOutcome(
                        SplitOutcomeKind.PENDING, "Session committed — waiting for the result",
                        "All ${s.apks.size} APKs were streamed and the session committed. The STATUS_* broadcast has not arrived yet; the system may still show a confirmation dialog."
                    )
                }
                progress = null
                copying = false
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                if (s.tempDir != null) {
                    withContext(Dispatchers.IO) { runCatching { Native.deletePath(s.tempDir) } }
                    set = s.copy(tempDir = null)
                    consumed = true
                }
                progress = null
                outcome = SplitOutcome(
                    SplitOutcomeKind.FAILURE, "Install session failed",
                    e.message ?: e.javaClass.simpleName
                )
                copying = false
            }
        }
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        EjTopBar(
            title = "Split install",
            subtitle = when {
                scanning -> "Reading APK set…"
                copying -> "Streaming into a PackageInstaller session…"
                pending -> "Waiting for the system installer…"
                else -> set?.let { "${it.packageName} · ${it.apks.size} APK(s)" } ?: "Base APK + split APKs"
            },
            leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
        ) {
            IconBtn(Icons.Default.Refresh, "Rescan", enabled = !busy && path.isNotBlank()) { scanNow() }
        }
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
        if (scanning || copying) LinearProgressIndicator(Modifier.fillMaxWidth())

        Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(bottom = 24.dp)) {
            SectionCard("Source") {
                OutlinedTextField(
                    value = path,
                    onValueChange = { if (!busy) path = it },
                    enabled = !busy,
                    singleLine = true,
                    label = { Text("Absolute path", fontSize = 12.sp) },
                    placeholder = { Text("/sdcard/Download/MyApp.apks", fontSize = 12.sp) },
                    trailingIcon = {
                        if (path.isNotEmpty() && !busy) {
                            IconBtn(Icons.Default.Close, "Clear path") { path = "" }
                        }
                    },
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 4.dp)
                )
                Row(Modifier.padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                    Button(onClick = { scanNow() }, enabled = !busy && path.isNotBlank()) { Text("SCAN") }
                }
                Text(
                    "Folder holding base + config splits, or an .apks/.xapk/.zip archive. Archives are extracted to app cache with libejcore, then removed.",
                    fontSize = 10.sp, lineHeight = 14.sp,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 10.dp)
                )
            }

            if (!canInstall) {
                SectionCard("Install permission") {
                    Text(
                        "Android has not allowed EJ Manager to install unknown apps. The package installer rejects sessions until this is enabled.",
                        fontSize = 12.sp, lineHeight = 17.sp,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)
                    )
                    OutlinedButton(
                        onClick = { openInstallSettings() },
                        enabled = !busy,
                        modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp)
                    ) { Text("ALLOW UNKNOWN APPS") }
                }
            }

            scanError?.let { message ->
                SectionCard("Can't scan this APK set") {
                    Text(
                        message, fontSize = 12.sp, lineHeight = 17.sp,
                        color = MaterialTheme.colorScheme.error,
                        modifier = Modifier.padding(horizontal = 16.dp, vertical = 10.dp)
                    )
                }
            }

            outcome?.let { result ->
                val color = when (result.kind) {
                    SplitOutcomeKind.SUCCESS -> Ej.colors.success
                    SplitOutcomeKind.FAILURE -> MaterialTheme.colorScheme.error
                    SplitOutcomeKind.PENDING -> Ej.colors.warning
                }
                SectionCard("Installer result") {
                    Surface(
                        color = color.copy(alpha = 0.12f),
                        shape = RoundedCornerShape(6.dp),
                        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 6.dp)
                    ) {
                        Column(Modifier.padding(12.dp)) {
                            Text(result.title, fontSize = 13.sp, fontWeight = FontWeight.Medium, color = color)
                            Text(
                                result.detail, fontSize = 11.sp, lineHeight = 16.sp,
                                color = MaterialTheme.colorScheme.onSurface,
                                modifier = Modifier.padding(top = 4.dp)
                            )
                        }
                    }
                }
            }

            val s = set
            if (s != null) {
                SectionCard(
                    "Package",
                    note = "PackageManager parsed the base archive. The platform still verifies signer continuity and every split against the base at install time."
                ) {
                    FactRow("Label", s.label, mono = false)
                    FactRow("Package", s.packageName)
                    FactRow("Source", s.source)
                    FactRow("Version", "${s.versionName ?: "-"} (${s.versionCode})")
                    FactRow("SDK", "min ${s.minSdk} · target ${s.targetSdk}")
                    FactRow("Base", s.base.name)
                    FactRow("Splits", s.splits.size.toString())
                    if (s.abis.isNotEmpty()) FactRow("ABIs", s.abis.joinToString(", "))
                    if (s.languages.isNotEmpty()) FactRow("Languages", s.languages.joinToString(", "))
                    if (s.otherConfigs.isNotEmpty()) FactRow("Configs", s.otherConfigs.joinToString(", "))
                    if (s.unreadable.isNotEmpty()) {
                        FactRow("Unreadable", "${s.unreadable.size}: ${s.unreadable.take(3).joinToString(", ")}")
                    }
                }

                Button(
                    onClick = { installNow() },
                    enabled = !busy && !consumed && canInstall,
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 8.dp)
                ) {
                    Text(
                        when {
                            copying -> "COPYING…"
                            pending -> "WAITING FOR SYSTEM…"
                            consumed -> "SCAN AGAIN TO REINSTALL"
                            !canInstall -> "INSTALL PERMISSION REQUIRED"
                            else -> "INSTALL ${s.apks.size} APK(s)"
                        }
                    )
                }

                if (copying) {
                    val p = progress
                    SectionCard("Copy progress") {
                        if (p != null) {
                            val fraction = if (p.total > 0) (p.copied.toFloat() / p.total).coerceIn(0f, 1f) else 0f
                            LinearProgressIndicator(
                                progress = { fraction },
                                modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp)
                            )
                            Text(
                                "${p.index + 1} / ${p.count} · ${p.fileName}",
                                fontSize = 11.sp, fontFamily = FontFamily.Monospace,
                                maxLines = 1, overflow = TextOverflow.Ellipsis,
                                modifier = Modifier.padding(horizontal = 16.dp)
                            )
                            Text(
                                "${Util.humanSize(p.copied)} of ${Util.humanSize(p.total)} · ${(fraction * 100).toInt()}%",
                                fontSize = 11.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 2.dp, bottom = 10.dp)
                            )
                        } else {
                            LinearProgressIndicator(Modifier.fillMaxWidth().padding(16.dp))
                        }
                    }
                }

                SectionCard(
                    "APK files (${s.apks.size})",
                    note = buildString {
                        append("Each file is streamed with a 64 KiB buffer into one MODE_FULL_INSTALL session; no APK is loaded whole.")
                        if (s.unreadable.isNotEmpty()) {
                            append(" ${s.unreadable.size} split(s) have no readable manifest; the platform may reject them.")
                        }
                    }
                ) {
                    s.apks.forEach { apk ->
                        Row(
                            Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 6.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Column(Modifier.weight(1f)) {
                                Text(
                                    apk.name, fontSize = 11.sp, fontFamily = FontFamily.Monospace,
                                    maxLines = 1, overflow = TextOverflow.Ellipsis
                                )
                                Text(
                                    if (apk.isBase) "base APK" else (apk.splitName?.let { "split · $it" } ?: "split APK"),
                                    fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    maxLines = 1, overflow = TextOverflow.Ellipsis
                                )
                            }
                            Tag(if (apk.isBase) "BASE" else "SPLIT",
                                if (apk.isBase) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)
                            Text(
                                Util.compactSize(apk.size), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                                modifier = Modifier.padding(start = 8.dp)
                            )
                        }
                    }
                }

                Text(
                    "The platform performs signature verification; this screen does not re-sign or verify APKS metadata. There is no downgrade or rollback control: the system installer decides based on version codes. If it asks for confirmation, approve it and come back for STATUS_SUCCESS or the exact failure.",
                    fontSize = 10.sp, lineHeight = 15.sp,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(horizontal = 20.dp, vertical = 4.dp)
                )
            } else if (!scanning && scanError == null && outcome == null) {
                EmptyState(
                    "No APK set scanned",
                    "Enter an absolute path and tap SCAN. A valid set has exactly one base APK plus optional config splits.",
                    Modifier.padding(top = 16.dp)
                )
            }
        }
    }
}

@Composable
private fun SectionCard(title: String, note: String? = null, content: @Composable ColumnScope.() -> Unit) {
    Surface(
        color = MaterialTheme.colorScheme.surfaceContainer,
        shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 5.dp)
    ) {
        Column(Modifier.padding(bottom = 4.dp)) {
            Text(
                title, fontSize = 12.sp, fontWeight = FontWeight.Medium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 10.dp, bottom = 2.dp)
            )
            content()
            if (note != null) Text(
                note, fontSize = 10.sp, lineHeight = 14.sp,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 6.dp)
            )
        }
    }
}

@Composable
private fun Tag(text: String, color: Color) {
    Text(
        text, fontSize = 9.sp, fontFamily = FontFamily.Monospace, color = color,
        modifier = Modifier.padding(start = 6.dp).clip(RoundedCornerShape(3.dp))
            .background(color.copy(alpha = 0.16f)).padding(horizontal = 5.dp, vertical = 2.dp)
    )
}
