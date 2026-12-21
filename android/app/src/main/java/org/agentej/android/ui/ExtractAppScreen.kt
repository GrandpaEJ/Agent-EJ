package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextField
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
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
import org.agentej.android.AppEntry
import org.agentej.android.RootStatus
import org.agentej.android.Util
import org.agentej.android.Workspace
import org.agentej.android.detectRoot
import org.agentej.android.extractApp
import org.agentej.android.loadInstalledApps
import java.util.Locale

/** MT's "Extract app": pick an installed app, copy its base + split APKs to a folder. */
@Composable
fun ExtractAppScreen(onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val snack = remember { SnackbarHostState() }
    var apps by remember { mutableStateOf<List<AppEntry>>(emptyList()) }
    var loading by remember { mutableStateOf(true) }
    var error by remember { mutableStateOf<String?>(null) }
    var reload by remember { mutableIntStateOf(0) }
    var query by rememberSaveable { mutableStateOf("") }
    var root by remember { mutableStateOf<RootStatus?>(null) }
    var busy by remember { mutableStateOf<String?>(null) }
    var dest by rememberSaveable { mutableStateOf(Util.join(Workspace.output, "apps")) }
    var editOpen by remember { mutableStateOf(false) }
    var draft by remember { mutableStateOf("") }

    LaunchedEffect(reload) {
        loading = true
        error = null
        val result = withContext(Dispatchers.IO) { runCatching { loadInstalledApps(context) } }
        loading = false
        result.onSuccess { apps = it }.onFailure { error = it.message ?: it.javaClass.simpleName }
        root = withContext(Dispatchers.IO) {
            runCatching { detectRoot() }.getOrElse { RootStatus(false, it.message ?: "root check failed") }
        }
    }

    val shown = remember(apps, query) {
        val needle = query.trim().lowercase(Locale.US)
        val matching = if (needle.isEmpty()) apps else apps.filter {
            it.label.lowercase(Locale.US).contains(needle) || it.packageName.lowercase(Locale.US).contains(needle)
        }
        matching.sortedBy { it.label.lowercase(Locale.US) }
    }

    fun extract(app: AppEntry) {
        if (busy != null) return
        val folder = dest.trim()
        if (!folder.startsWith("/")) {
            scope.launch { snack.showSnackbar("Folder must be an absolute path") }
            return
        }
        busy = app.packageName
        scope.launch {
            val r = withContext(Dispatchers.IO) {
                extractApp(context, app.packageName, folder, root?.available == true)
            }
            busy = null
            snack.showSnackbar(if (r.ok) "${app.label}: ${r.message}" else "Extract failed — ${r.message}")
        }
    }

    Box(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        Column(Modifier.fillMaxSize()) {
            EjTopBar(
                title = "Extract APK",
                subtitle = when {
                    loading && apps.isEmpty() -> "Reading installed apps…"
                    apps.isEmpty() -> "No apps"
                    else -> "${apps.size} apps · base + split APKs"
                },
                leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
            ) {
                IconBtn(Icons.Default.Refresh, "Reload apps", enabled = !loading) { reload++ }
            }
            HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
            Row(
                Modifier.fillMaxWidth().padding(start = 14.dp, end = 4.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("To", fontSize = 11.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                Text(
                    dest, fontSize = 11.sp, fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurface,
                    maxLines = 1, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f).padding(horizontal = 8.dp)
                )
                TextButton(onClick = { draft = dest; editOpen = true }) { Text("CHANGE", fontSize = 11.sp) }
            }
            TextField(
                value = query, onValueChange = { query = it },
                placeholder = { Text("Search label or package", fontSize = 13.sp) },
                leadingIcon = { Icon(Icons.Default.Search, null, Modifier.size(18.dp)) },
                trailingIcon = { if (query.isNotEmpty()) IconBtn(Icons.Default.Close, "Clear search") { query = "" } },
                singleLine = true,
                colors = TextFieldDefaults.colors(
                    focusedContainerColor = Color.Transparent, unfocusedContainerColor = Color.Transparent,
                    focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent
                ),
                modifier = Modifier.fillMaxWidth()
            )
            if (loading) LinearProgressIndicator(Modifier.fillMaxWidth())
            when {
                apps.isEmpty() && error != null -> EmptyState("Can't read installed apps", error.orEmpty(), Modifier.weight(1f))
                shown.isEmpty() && !loading -> EmptyState("No matching apps", "Change the search text.", Modifier.weight(1f))
                else -> LazyColumn(Modifier.weight(1f).fillMaxWidth()) {
                    items(shown, key = { it.packageName }) { app ->
                        val extracting = busy == app.packageName
                        Row(
                            Modifier.fillMaxWidth()
                                .clickable(enabled = busy == null) { extract(app) }
                                .padding(horizontal = 12.dp, vertical = 8.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            AppIcon(app.packageName, app.label, 40.dp)
                            Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                                Text(app.label, fontSize = 15.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                Text(
                                    "${app.packageName} · v${app.versionName ?: "-"}",
                                    fontSize = 11.sp, fontFamily = FontFamily.Monospace,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    maxLines = 1, overflow = TextOverflow.Ellipsis
                                )
                            }
                            if (extracting) CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp)
                            else Text(
                                "EXTRACT", fontSize = 11.sp, fontWeight = FontWeight.SemiBold,
                                color = MaterialTheme.colorScheme.primary
                            )
                        }
                        HorizontalDivider(
                            Modifier.padding(start = 64.dp),
                            color = MaterialTheme.colorScheme.outlineVariant
                        )
                    }
                }
            }
        }
        SnackbarHost(snack, Modifier.align(Alignment.BottomCenter))
    }

    if (editOpen) AlertDialog(
        onDismissRequest = { editOpen = false },
        title = { Text("Extract to folder", fontSize = 17.sp) },
        text = {
            Column {
                Text(
                    "Absolute folder for the base and split APKs:",
                    fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant
                )
                OutlinedTextField(
                    value = draft, onValueChange = { draft = it },
                    singleLine = true, label = { Text("Folder path", fontSize = 12.sp) },
                    modifier = Modifier.fillMaxWidth().padding(top = 8.dp)
                )
                Text(
                    "Single-APK apps become <label>_<version>.apk; split apps become a <label>_<version>/ folder. Never overwrites.",
                    fontSize = 10.sp, lineHeight = 14.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 6.dp)
                )
            }
        },
        confirmButton = {
            TextButton(
                enabled = draft.trim().startsWith("/") && busy == null,
                onClick = { dest = draft.trim(); editOpen = false }
            ) { Text("USE FOLDER") }
        },
        dismissButton = { TextButton(onClick = { editOpen = false }) { Text("CANCEL") } }
    )
}
