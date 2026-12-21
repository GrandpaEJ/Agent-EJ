package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.Build
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.KeyboardArrowUp
import androidx.compose.material.icons.filled.List
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalDrawerSheet
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.agentej.android.Prefs
import org.agentej.android.Route
import org.agentej.android.Util
import org.agentej.android.Workspace

private data class Volume(val used: Long, val total: Long)

/** MT-style drawer: app header (with theme toggle), collapsible Local/Tools/Bookmarks and compact rows. */
@Composable
fun DrawerContent(
    current: String, prefs: Prefs, onOpen: (String) -> Unit, onRoute: (Route) -> Unit,
    dark: Boolean = true, onToggleDark: () -> Unit = {}
) {
    val context = LocalContext.current
    val home = remember { Native.homePath() }
    var internal by remember { mutableStateOf<Volume?>(null) }
    var localOpen by rememberSaveable { mutableStateOf(true) }
    var toolsOpen by rememberSaveable { mutableStateOf(true) }
    var bookmarksOpen by rememberSaveable { mutableStateOf(true) }
    LaunchedEffect(Unit) {
        withContext(Dispatchers.IO) {
            val s = Native.diskStats(home).split('\t')
            internal = Volume(s.getOrNull(0)?.toLongOrNull() ?: 0, s.getOrNull(1)?.toLongOrNull() ?: 0)
        }
    }
    val cur = current.trimEnd('/').ifEmpty { "/" }
    val bookmarks = listOf("$home/Download", "$home/Documents", "$home/Android/data") +
        prefs.bookmarks.filter { it !in setOf("$home/Download", "$home/Documents", "$home/Android/data") }

    ModalDrawerSheet(
        drawerContainerColor = MaterialTheme.colorScheme.surface,
        modifier = Modifier.width(288.dp)
    ) {
        Column(Modifier.fillMaxHeight().safeDrawingPadding().verticalScroll(rememberScrollState())) {
            Row(
                Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 16.dp, bottom = 12.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    Modifier.size(36.dp).clip(RoundedCornerShape(50))
                        .background(MaterialTheme.colorScheme.primaryContainer),
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        "EJ", fontSize = 13.sp, fontWeight = FontWeight.Bold,
                        color = MaterialTheme.colorScheme.onPrimaryContainer
                    )
                }
                Column(Modifier.weight(1f).padding(start = 12.dp)) {
                    Text("EJ Manager", fontSize = 18.sp, fontWeight = FontWeight.SemiBold)
                    Text(
                        "agent-ej core ${Native.version().substringAfter("core ", "").substringBefore(" (", "")}",
                        fontSize = 11.sp, fontFamily = FontFamily.Monospace,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        maxLines = 1, overflow = TextOverflow.Ellipsis
                    )
                }
                IconBtn(
                    if (dark) EjIcons.Moon else EjIcons.Sun,
                    if (dark) "Switch to light theme" else "Switch to dark theme",
                    tint = MaterialTheme.colorScheme.onSurfaceVariant,
                    onClick = onToggleDark
                )
            }
            HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)

            Section("Local", localOpen) { localOpen = !localOpen }
            if (localOpen) {
                DrawerRow(EjIcons.Phone, "Internal storage", cur == home.trimEnd('/'), internal) { onOpen(home) }
                DrawerRow(EjIcons.Folder, "EJ workspace", cur == Workspace.root) { onOpen(Workspace.root) }
                DrawerRow(Icons.Default.Home, "Root  /", cur == "/") { onOpen("/") }
            }

            Section("Tools", toolsOpen) { toolsOpen = !toolsOpen }
            if (toolsOpen) {
                DrawerRow(EjIcons.Phone, "App manager", false) { onRoute(Route.AppManager) }
                DrawerRow(EjIcons.Extract, "Extract APK", false) { onRoute(Route.ExtractApp) }
                DrawerRow(Icons.Default.Edit, "APK icon", false) { onRoute(Route.ApkIcon()) }
                DrawerRow(Icons.Default.Add, "Split install", false) { onRoute(Route.SplitInstall()) }
                DrawerRow(EjIcons.Tools, "File tools", false) { onRoute(Route.FileTools) }
                DrawerRow(EjIcons.Zip, "Archive", false) { onRoute(Route.Archive()) }
                DrawerRow(EjIcons.Share, "FTP server", false) { onRoute(Route.Ftp) }
                DrawerRow(EjIcons.Share, "FTP client", false) { onRoute(Route.FtpClient) }
                DrawerRow(Icons.Default.PlayArrow, "Terminal", false) { onRoute(Route.Terminal) }
                DrawerRow(Icons.Default.List, "Logcat", false) { onRoute(Route.Logcat) }
                DrawerRow(Icons.Default.Build, "Processes", false) { onRoute(Route.Processes) }
                DrawerRow(Icons.Default.Info, "Diagnostics", false) { onRoute(Route.Diagnostics) }
            }

            Section("Bookmarks", bookmarksOpen) { bookmarksOpen = !bookmarksOpen }
            if (bookmarksOpen) bookmarks.forEach { p ->
                DrawerRow(
                    EjIcons.Bookmark,
                    if (p.startsWith("$home/")) p.removePrefix("$home/") else Util.title(p),
                    cur == p,
                    onRemove = if (p in prefs.bookmarks) ({ prefs.toggleBookmark(p) }) else null
                ) { onOpen(p) }
            }
        }
    }
}

/** MT section header: small grey label on the left, collapse chevron on the right. */
@Composable
private fun Section(label: String, open: Boolean, onToggle: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().padding(start = 16.dp, top = 10.dp, bottom = 2.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(
            label, fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.weight(1f)
        )
        TextButton(onClick = onToggle, modifier = Modifier.height(32.dp)) {
            Icon(
                if (open) Icons.Default.KeyboardArrowUp else Icons.Default.KeyboardArrowDown,
                contentDescription = if (open) "Collapse $label" else "Expand $label",
                tint = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.size(20.dp)
            )
        }
    }
}

/** One MT drawer row: 30 dp icon badge, single 15 sp label, 52 dp pitch. */
@Composable
private fun DrawerRow(
    icon: ImageVector,
    label: String,
    active: Boolean,
    vol: Volume? = null,
    onRemove: (() -> Unit)? = null,
    onClick: () -> Unit
) {
    val accent = MaterialTheme.colorScheme.primary
    Row(
        Modifier.fillMaxWidth().heightIn(min = 52.dp)
            .background(if (active) Ej.colors.selection else MaterialTheme.colorScheme.surface)
            .clickable(onClick = onClick).padding(start = 14.dp, end = 4.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Box(
            Modifier.size(30.dp).clip(RoundedCornerShape(50))
                .background(MaterialTheme.colorScheme.surfaceContainerHigh),
            contentAlignment = Alignment.Center
        ) {
            Icon(icon, null, tint = if (active) accent else MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.size(17.dp))
        }
        Column(Modifier.weight(1f).padding(start = 14.dp, top = 4.dp, bottom = 4.dp)) {
            if (vol != null && vol.total > 0) {
                val pct = ((vol.used.toDouble() / vol.total) * 100.0).toInt().coerceIn(0, 100)
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(label, fontSize = 15.sp, color = if (active) accent else MaterialTheme.colorScheme.onSurface)
                    LinearProgressIndicator(
                        progress = { (vol.used.toDouble() / vol.total).toFloat().coerceIn(0f, 1f) },
                        modifier = Modifier.weight(1f).padding(start = 10.dp).height(3.dp),
                        trackColor = MaterialTheme.colorScheme.surfaceContainerHighest,
                        gapSize = 0.dp,
                        drawStopIndicator = {}
                    )
                    Text(
                        "$pct%", fontSize = 10.sp, fontFamily = FontFamily.Monospace,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(start = 6.dp)
                    )
                }
                Text(
                    "${Util.compactSize(vol.used)} used, ${Util.compactSize(vol.total - vol.used)} available",
                    fontSize = 11.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 1, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 3.dp)
                )
            } else Text(
                label, fontSize = 15.sp,
                color = if (active) accent else MaterialTheme.colorScheme.onSurface,
                maxLines = 1, overflow = TextOverflow.Ellipsis
            )
        }
        if (onRemove != null) IconBtn(Icons.Default.Close, "Remove bookmark $label",
            tint = MaterialTheme.colorScheme.onSurfaceVariant, onClick = onRemove)
    }
}
