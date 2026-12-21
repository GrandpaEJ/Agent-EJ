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
import androidx.compose.material.icons.filled.List
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalDrawerSheet
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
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

/** MT-style drawer: app header, Local storages, Tools, Bookmarks — one compact line per row. */
@Composable
fun DrawerContent(current: String, prefs: Prefs, onOpen: (String) -> Unit, onRoute: (Route) -> Unit) {
    val context = LocalContext.current
    val home = remember { Native.homePath() }
    val appDir = remember { context.filesDir.absolutePath }
    var internal by remember { mutableStateOf<Volume?>(null) }
    LaunchedEffect(Unit) {
        withContext(Dispatchers.IO) {
            val s = Native.diskStats(home).split('\t')
            internal = Volume(s.getOrNull(0)?.toLongOrNull() ?: 0, s.getOrNull(1)?.toLongOrNull() ?: 0)
        }
    }
    val cur = current.trimEnd('/').ifEmpty { "/" }

    ModalDrawerSheet(
        drawerContainerColor = MaterialTheme.colorScheme.surface,
        modifier = Modifier.width(288.dp)
    ) {
        Column(Modifier.fillMaxHeight().safeDrawingPadding().verticalScroll(rememberScrollState())) {
            Row(
                Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 18.dp, bottom = 14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    Modifier.size(36.dp).clip(RoundedCornerShape(8.dp))
                        .background(MaterialTheme.colorScheme.primaryContainer),
                    contentAlignment = Alignment.Center
                ) {
                    Text("EJ", fontSize = 13.sp, fontWeight = FontWeight.Bold, color = MaterialTheme.colorScheme.onPrimaryContainer)
                }
                Column(Modifier.padding(start = 12.dp)) {
                    Text("EJ Manager", fontSize = 17.sp, fontWeight = FontWeight.SemiBold)
                    Text(
                        Native.version(), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
                        color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis
                    )
                }
            }
            HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)

            Section("Local")
            DrawerRow(EjIcons.Phone, "Internal storage", cur == home.trimEnd('/'), internal) { onOpen(home) }
            DrawerRow(EjIcons.Folder, "EJ workspace", cur == Workspace.root) { onOpen(Workspace.root) }
            DrawerRow(Icons.Default.Home, "Root  /", cur == "/") { onOpen("/") }
            DrawerRow(Icons.Default.Lock, "App files", cur == appDir) { onOpen(appDir) }

            HorizontalDivider(Modifier.padding(top = 8.dp), color = MaterialTheme.colorScheme.outlineVariant)
            Section("Tools")
            DrawerRow(EjIcons.Phone, "App manager", false) { onRoute(Route.AppManager) }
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

            HorizontalDivider(Modifier.padding(top = 8.dp), color = MaterialTheme.colorScheme.outlineVariant)
            Section("Bookmarks")
            val defaults = listOf("$home/Download", "$home/Documents", "$home/Android/data")
            (defaults + prefs.bookmarks.filter { it !in defaults }).forEach { p ->
                DrawerRow(
                    EjIcons.Bookmark, if (p.startsWith("$home/")) p.removePrefix("$home/") else Util.title(p), cur == p,
                    onRemove = if (p in prefs.bookmarks) ({ prefs.toggleBookmark(p) }) else null
                ) { onOpen(p) }
            }
        }
    }
}

@Composable
private fun Section(label: String) {
    Text(
        label, fontSize = 12.sp, fontWeight = FontWeight.Medium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(start = 18.dp, top = 12.dp, bottom = 4.dp)
    )
}

/** One MT drawer row: 28 dp icon badge, single 15 sp label, 48 dp pitch. */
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
    Column(
        Modifier.fillMaxWidth()
            .background(if (active) Ej.colors.selection else MaterialTheme.colorScheme.surface)
            .clickable(onClick = onClick)
    ) {
        Row(
            Modifier.fillMaxWidth().heightIn(min = 48.dp).padding(start = 16.dp, end = 4.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                Modifier.size(28.dp).clip(RoundedCornerShape(50)).background(MaterialTheme.colorScheme.surfaceContainerHigh),
                contentAlignment = Alignment.Center
            ) {
                Icon(icon, null, tint = if (active) accent else MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.size(16.dp))
            }
            Text(
                label, fontSize = 15.sp,
                color = if (active) accent else MaterialTheme.colorScheme.onSurface,
                maxLines = 1, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.weight(1f).padding(start = 14.dp)
            )
            if (onRemove != null) IconBtn(Icons.Default.Close, "Remove bookmark $label",
                tint = MaterialTheme.colorScheme.onSurfaceVariant, onClick = onRemove)
        }
        if (vol != null && vol.total > 0) Column(Modifier.padding(start = 58.dp, end = 16.dp, bottom = 8.dp)) {
            LinearProgressIndicator(
                progress = { (vol.used.toDouble() / vol.total).toFloat().coerceIn(0f, 1f) },
                modifier = Modifier.fillMaxWidth(),
                trackColor = MaterialTheme.colorScheme.surfaceContainerHighest,
                gapSize = 0.dp,
                drawStopIndicator = {}
            )
            Text(
                "${Util.compactSize(vol.used)} used, ${Util.compactSize(vol.total - vol.used)} free",
                fontSize = 11.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(top = 5.dp)
            )
        }
    }
}
