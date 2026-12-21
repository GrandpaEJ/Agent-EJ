package org.agentej.android.ui

import android.app.Activity
import android.content.Intent
import android.net.Uri
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Tab
import androidx.compose.material3.TabRow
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
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.graphics.drawable.toBitmap
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.AppDetail
import org.agentej.android.AppEntry
import org.agentej.android.CommandResult
import org.agentej.android.ComponentRow
import org.agentej.android.PermissionRow
import org.agentej.android.RootAction
import org.agentej.android.RootStatus
import org.agentej.android.Util
import org.agentej.android.apksBackupPath
import org.agentej.android.apksBundleName
import org.agentej.android.backupApks
import org.agentej.android.backupAsApks
import org.agentej.android.defaultBackupDir
import org.agentej.android.detectRoot
import org.agentej.android.extractApp
import org.agentej.android.launchActivity
import org.agentej.android.launchPackage
import org.agentej.android.loadAppDetail
import org.agentej.android.loadInstalledApps
import org.agentej.android.openAppInfo
import org.agentej.android.rootAction
import org.agentej.android.sdkLabel
import org.agentej.android.setComponentEnabled
import org.agentej.android.shareApk
import java.util.Locale

private const val TAB_USER = 0
private const val TAB_SYSTEM = 1
private const val FLT_ALL = 0
private const val FLT_FROZEN = 1
private const val FLT_NOT_FROZEN = 2
private const val FLT_DISABLED = 3
private const val FLT_SPLIT = 4
private const val TAB_INFO = 0
private const val TAB_PERMISSIONS = 1
private const val TAB_COMPONENTS = 2
private const val COMPONENT_ROWS = 60
private const val PERMISSION_ROWS = 150
private val FILTERS = listOf("ALL", "Frozen", "Not frozen", "Disabled", "Split APK")
private val SORTS = listOf("By name", "By size", "By update time")
private class ComponentRef(val kind: String, val row: ComponentRow)

/** MT-style App Management: User/System tabs, filters, app cards and per-package detail. */
@Composable
fun AppManagerScreen(onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val snack = remember { SnackbarHostState() }
    val notify: (String) -> Unit = { message -> scope.launch { snack.showSnackbar(message) } }
    var apps by remember { mutableStateOf<List<AppEntry>>(emptyList()) }
    var loading by remember { mutableStateOf(true) }
    var error by remember { mutableStateOf<String?>(null) }
    var reload by remember { mutableIntStateOf(0) }
    var rootProbe by remember { mutableIntStateOf(0) }
    var root by remember { mutableStateOf<RootStatus?>(null) }
    var query by rememberSaveable { mutableStateOf("") }
    var searchOpen by rememberSaveable { mutableStateOf(false) }
    var tab by rememberSaveable { mutableIntStateOf(TAB_USER) }
    var filter by rememberSaveable { mutableIntStateOf(FLT_ALL) }
    var sort by rememberSaveable { mutableIntStateOf(2) }
    var selected by rememberSaveable { mutableStateOf<String?>(null) }
    var extracting by remember { mutableStateOf<String?>(null) }
    var pendingUninstall by remember { mutableStateOf<String?>(null) }

    val uninstaller = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val pkg = pendingUninstall
        pendingUninstall = null
        val done = result.resultCode == Activity.RESULT_OK
        if (pkg != null) notify(if (done) "$pkg uninstalled" else "Uninstall not completed")
        if (done) selected = null
        reload++
    }

    LaunchedEffect(reload) {
        if (apps.isEmpty()) loading = true
        error = null
        val result = withContext(Dispatchers.IO) { runCatching { loadInstalledApps(context) } }
        loading = false
        result.onSuccess { apps = it }.onFailure { error = it.message ?: it.javaClass.simpleName }
    }
    LaunchedEffect(rootProbe) {
        root = withContext(Dispatchers.IO) {
            runCatching { detectRoot() }.getOrElse { RootStatus(false, it.message ?: "root check failed") }
        }
    }

    fun quickExtract(app: AppEntry) {
        if (extracting != null) return
        extracting = app.packageName
        scope.launch {
            val r = withContext(Dispatchers.IO) {
                extractApp(context, app.packageName, defaultBackupDir(app.packageName), root?.available == true)
            }
            extracting = null
            notify(if (r.ok) "${app.label}: ${r.message}" else "Extract failed — ${r.message}")
        }
    }

    BackHandler(enabled = selected != null) { selected = null }
    val userCount = apps.count { !it.system }
    val systemCount = apps.count { it.system }
    val shown = remember(apps, query, tab, filter, sort) {
        val needle = query.trim().lowercase(Locale.US)
        val matching = apps.filter { app ->
            (if (tab == TAB_USER) !app.system else app.system) &&
                when (filter) {
                    FLT_FROZEN, FLT_DISABLED -> !app.enabled
                    FLT_NOT_FROZEN -> app.enabled
                    FLT_SPLIT -> app.splits > 0
                    else -> true
                } &&
                (needle.isEmpty() || app.label.lowercase(Locale.US).contains(needle) ||
                    app.packageName.lowercase(Locale.US).contains(needle))
        }
        when (sort) {
            1 -> matching.sortedWith(compareByDescending<AppEntry> { it.size }.thenBy { it.label.lowercase(Locale.US) })
            2 -> matching.sortedWith(compareByDescending<AppEntry> { it.updateTime }.thenBy { it.label.lowercase(Locale.US) })
            else -> matching.sortedBy { it.label.lowercase(Locale.US) }
        }
    }

    Box(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        val current = selected
        if (current == null) {
            Column(Modifier.fillMaxSize()) {
                val rootText = root?.let { if (it.available) "root" else "no root" } ?: "checking root"
                EjTopBar(
                    title = "App Management",
                    subtitle = if (apps.isEmpty() && loading) "Reading installed apps…" else
                        "$userCount user · $systemCount system · $rootText",
                    leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
                ) {
                    IconBtn(Icons.Default.Search, "Search apps") {
                        searchOpen = !searchOpen
                        if (!searchOpen) query = ""
                    }
                    RootBadge(root) { rootProbe++ }
                    IconBtn(Icons.Default.Refresh, "Reload apps", enabled = !loading) { reload++; rootProbe++ }
                }
                TabRow(selectedTabIndex = tab, containerColor = MaterialTheme.colorScheme.surface) {
                    listOf("USER APP ($userCount)", "SYSTEM APP ($systemCount)").forEachIndexed { i, label ->
                        Tab(
                            selected = tab == i, onClick = { tab = i },
                            text = { Text(label, fontSize = 12.sp,
                                fontWeight = if (tab == i) FontWeight.SemiBold else FontWeight.Normal) }
                        )
                    }
                }
                HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
                if (loading) LinearProgressIndicator(Modifier.fillMaxWidth())
                if (searchOpen || query.isNotEmpty()) SearchField(query) { query = it }
                SortLine(tab = tab, sort = sort, query = query, onSort = { sort = it })
                LazyRow(
                    Modifier.fillMaxWidth(), contentPadding = PaddingValues(horizontal = 12.dp),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    itemsIndexed(FILTERS) { i, label ->
                        FilterChip(
                            selected = filter == i, onClick = { filter = i },
                            label = { Text(label, fontSize = 12.sp) },
                            colors = FilterChipDefaults.filterChipColors(
                                selectedContainerColor = MaterialTheme.colorScheme.primary,
                                selectedLabelColor = MaterialTheme.colorScheme.onPrimary
                            )
                        )
                    }
                }
                Box(Modifier.weight(1f).fillMaxWidth()) {
                    when {
                        apps.isEmpty() && error != null -> EmptyState("Can't read installed apps", error.orEmpty())
                        apps.isEmpty() && !loading -> EmptyState("No apps", "PackageManager returned no installed packages.")
                        shown.isEmpty() -> EmptyState("No matching apps", "Change the search, filter or tab.")
                        else -> LazyColumn(
                            Modifier.fillMaxSize(),
                            contentPadding = PaddingValues(start = 12.dp, end = 12.dp, top = 6.dp, bottom = 16.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp)
                        ) {
                            items(shown, key = { it.packageName }) { app ->
                                AppCard(
                                    app = app,
                                    extracting = extracting == app.packageName,
                                    enabled = extracting == null,
                                    onOpen = { selected = app.packageName },
                                    onExtract = { quickExtract(app) }
                                )
                            }
                        }
                    }
                }
            }
        } else {
            AppDetailScreen(
                packageName = current, root = root, onBack = { selected = null },
                notify = notify, onChanged = { reload++ }, onRootProbe = { rootProbe++ },
                onUninstall = { pkg ->
                    pendingUninstall = pkg
                    runCatching { uninstaller.launch(Intent(Intent.ACTION_DELETE, Uri.parse("package:$pkg"))) }
                        .onFailure {
                            pendingUninstall = null
                            notify("Can't open uninstaller: ${it.message ?: it.javaClass.simpleName}")
                        }
                }
            )
        }
        SnackbarHost(snack, Modifier.align(Alignment.BottomCenter))
    }
}

@Composable
private fun RootBadge(root: RootStatus?, onRetry: (() -> Unit)? = null) {
    val on = root?.available == true
    val color = when {
        root == null -> MaterialTheme.colorScheme.onSurfaceVariant
        on -> Ej.colors.success
        else -> MaterialTheme.colorScheme.onSurfaceVariant
    }
    Text(
        when { root == null -> "CHECKING"; on -> "ROOT"; else -> "NO ROOT" },
        fontSize = 9.sp, fontFamily = FontFamily.Monospace, color = color,
        modifier = (if (onRetry == null) Modifier else Modifier.clickable(onClick = onRetry))
            .clip(RoundedCornerShape(4.dp)).background(color.copy(alpha = 0.14f)).padding(horizontal = 6.dp, vertical = 3.dp)
    )
}

@Composable
private fun SearchField(query: String, onChange: (String) -> Unit) {
    TextField(
        value = query, onValueChange = onChange,
        placeholder = { Text("Search label or package", fontSize = 13.sp) },
        leadingIcon = { Icon(Icons.Default.Search, null, Modifier.size(18.dp)) },
        trailingIcon = { if (query.isNotEmpty()) IconBtn(Icons.Default.Close, "Clear search") { onChange("") } },
        singleLine = true,
        colors = TextFieldDefaults.colors(
            focusedContainerColor = Color.Transparent, unfocusedContainerColor = Color.Transparent,
            focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent
        ),
        modifier = Modifier.fillMaxWidth()
    )
}

/** MT's "User App · By update time ▾" line: taps open the sort menu. */
@Composable
private fun SortLine(tab: Int, sort: Int, query: String, onSort: (Int) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Row(
        Modifier.fillMaxWidth().padding(start = 14.dp, end = 8.dp, top = 4.dp, bottom = 2.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Box {
            Row(
                Modifier.clip(RoundedCornerShape(6.dp)).clickable { open = true }
                    .padding(horizontal = 2.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    (if (tab == TAB_USER) "User App" else "System App") + " · " + SORTS[sort],
                    fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant
                )
                Icon(Icons.Default.KeyboardArrowDown, null,
                    tint = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.size(18.dp))
            }
            DropdownMenu(open, onDismissRequest = { open = false }) {
                SORTS.forEachIndexed { i, label ->
                    DropdownMenuItem(
                        text = { Text(label) },
                        leadingIcon = { Icon(Icons.Default.Check, null,
                            tint = if (sort == i) MaterialTheme.colorScheme.primary else Color.Transparent) },
                        onClick = { onSort(i); open = false }
                    )
                }
            }
        }
        Spacer(Modifier.weight(1f))
        if (query.isNotEmpty()) Text(
            "${query.trim().length} chars in search", fontSize = 10.sp,
            color = MaterialTheme.colorScheme.onSurfaceVariant
        )
    }
}

/** MT app card: 48 dp icon, name, version + size, package, and a round Extract button. */
@Composable
private fun AppCard(app: AppEntry, extracting: Boolean, enabled: Boolean, onOpen: () -> Unit, onExtract: () -> Unit) {
    Surface(
        color = MaterialTheme.colorScheme.surfaceContainerLow,
        shape = RoundedCornerShape(12.dp),
        border = BorderStroke(1.dp, MaterialTheme.colorScheme.outlineVariant),
        modifier = Modifier.fillMaxWidth().clickable(enabled = enabled, onClick = onOpen)
    ) {
        Row(Modifier.padding(horizontal = 12.dp, vertical = 10.dp), verticalAlignment = Alignment.CenterVertically) {
            AppIcon(app.packageName, app.label, 48.dp)
            Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                Text(app.label, fontSize = 15.5.sp, fontWeight = FontWeight.Medium,
                    maxLines = 1, overflow = TextOverflow.Ellipsis)
                Row(Modifier.padding(top = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text("v${app.versionName ?: "-"}", fontSize = 11.5.sp, fontFamily = FontFamily.Monospace,
                        color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1)
                    Text(Util.compactSize(app.size), fontSize = 11.5.sp, fontFamily = FontFamily.Monospace,
                        color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1,
                        modifier = Modifier.padding(start = 10.dp))
                    if (app.splits > 0) Badge("${app.splits + 1} APKS", MaterialTheme.colorScheme.tertiary)
                    if (!app.enabled) Badge("DISABLED", MaterialTheme.colorScheme.error)
                }
                Text(app.packageName, fontSize = 11.5.sp, fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 1.dp))
            }
            Box(
                Modifier.size(40.dp).clip(RoundedCornerShape(50))
                    .background(MaterialTheme.colorScheme.primary.copy(alpha = 0.14f))
                    .clickable(enabled = enabled, onClick = onExtract),
                contentAlignment = Alignment.Center
            ) {
                if (extracting) CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp)
                else Icon(EjIcons.Extract, "Extract APK", tint = MaterialTheme.colorScheme.primary,
                    modifier = Modifier.size(20.dp))
            }
        }
    }
}

@Composable
internal fun AppIcon(packageName: String, label: String, size: Dp) {
    val pm = LocalContext.current.packageManager
    var icon by remember(packageName) { mutableStateOf<ImageBitmap?>(null) }
    LaunchedEffect(packageName) {
        icon = withContext(Dispatchers.IO) {
            runCatching { pm.getApplicationInfo(packageName, 0).loadIcon(pm).toBitmap(96, 96).asImageBitmap() }
                .getOrNull()
        }
    }
    Box(Modifier.size(size).clip(RoundedCornerShape(8.dp)).background(MaterialTheme.colorScheme.surfaceContainerHighest),
        contentAlignment = Alignment.Center) {
        val bitmap = icon
        if (bitmap != null) Image(bitmap, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
        else Text(label.take(1).uppercase(Locale.US), fontSize = (size.value * 0.4f).sp,
            fontWeight = FontWeight.Bold, color = Ej.colors.tileGlyph)
    }
}

@Composable
private fun Badge(text: String, color: Color) {
    Text(text, fontSize = 9.sp, fontFamily = FontFamily.Monospace, color = color,
        modifier = Modifier.padding(start = 6.dp).clip(RoundedCornerShape(3.dp))
            .background(color.copy(alpha = 0.16f)).padding(horizontal = 5.dp, vertical = 2.dp))
}

@Composable
private fun SectionCard(title: String, note: String? = null, content: @Composable ColumnScope.() -> Unit) {
    Surface(color = MaterialTheme.colorScheme.surfaceContainer, shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 5.dp)) {
        Column(Modifier.padding(bottom = 4.dp)) {
            Text(title, fontSize = 12.sp, fontWeight = FontWeight.Medium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 10.dp, bottom = 2.dp))
            content()
            if (note != null) Text(note, fontSize = 10.sp, lineHeight = 14.sp,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 6.dp))
        }
    }
}

@Composable
private fun ActionGrid(actions: List<Pair<String, () -> Unit>>, enabled: Boolean) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp)) {
        actions.chunked(2).forEach { row ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                row.forEach { (label, action) ->
                    OutlinedButton(
                        onClick = action, enabled = enabled,
                        shape = RoundedCornerShape(8.dp),
                        contentPadding = androidx.compose.foundation.layout.PaddingValues(horizontal = 10.dp),
                        modifier = Modifier.weight(1f).height(40.dp)
                    ) {
                        Text(label, fontSize = 12.sp, fontWeight = FontWeight.Medium,
                            maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                }
                if (row.size == 1) Spacer(Modifier.weight(1f))
            }
        }
    }
}

@Composable
private fun AppDetailScreen(
    packageName: String, root: RootStatus?, onBack: () -> Unit, onRootProbe: () -> Unit,
    notify: (String) -> Unit, onChanged: () -> Unit, onUninstall: (String) -> Unit
) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var detail by remember(packageName) { mutableStateOf<AppDetail?>(null) }
    var loading by remember(packageName) { mutableStateOf(true) }
    var error by remember(packageName) { mutableStateOf<String?>(null) }
    var reload by remember { mutableIntStateOf(0) }
    var tab by rememberSaveable(packageName) { mutableIntStateOf(TAB_INFO) }
    var busy by remember { mutableStateOf<String?>(null) }
    var backupOpen by remember { mutableStateOf(false) }
    var backupPath by rememberSaveable(packageName) { mutableStateOf(defaultBackupDir(packageName)) }
    var backupDraft by remember { mutableStateOf("") }
    var lastBackup by rememberSaveable(packageName) { mutableStateOf<String?>(null) }
    var clearOpen by remember { mutableStateOf(false) }
    var picked by remember { mutableStateOf<ComponentRef?>(null) }

    LaunchedEffect(packageName, reload) {
        if (detail == null) loading = true
        error = null
        val result = withContext(Dispatchers.IO) { runCatching { loadAppDetail(context, packageName) } }
        loading = false
        result.onSuccess { detail = it }.onFailure { error = it.message ?: it.javaClass.simpleName }
    }

    fun run(label: String, onOk: (CommandResult) -> Unit = {}, block: () -> CommandResult) {
        if (busy != null) return
        busy = label
        scope.launch {
            val result = withContext(Dispatchers.IO) { block() }
            busy = null
            notify(if (result.ok) "$label: ${result.message}" else "$label failed — ${result.message}")
            if (result.ok) {
                onOk(result)
                reload++
                onChanged()
            }
        }
    }

    val d = detail
    Column(Modifier.fillMaxSize()) {
        Surface(color = MaterialTheme.colorScheme.surface) {
            Column {
                EjTopBar(
                    title = d?.label ?: packageName, subtitle = d?.packageName ?: "Reading package…",
                    leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
                ) {
                    RootBadge(root, onRootProbe)
                    IconBtn(Icons.Default.Refresh, "Reload details", enabled = !loading) { reload++ }
                }
                if (d != null) TabRow(selectedTabIndex = tab, containerColor = MaterialTheme.colorScheme.surface) {
                    listOf("Info", "Permissions (${d.permissions.size})",
                        "Components (${d.activities.size + d.services.size + d.receivers.size + d.providers.size})")
                        .forEachIndexed { i, label ->
                            Tab(selected = tab == i, onClick = { tab = i }, text = { Text(label, fontSize = 11.sp) })
                        }
                }
            }
        }
        if (loading || busy != null) LinearProgressIndicator(Modifier.fillMaxWidth())
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)

        if (d == null) {
            if (error != null) Column(Modifier.fillMaxSize()) {
                EmptyState("Can't read this app", error.orEmpty(), Modifier.weight(1f))
                TextButton(onClick = onBack,
                    modifier = Modifier.align(Alignment.CenterHorizontally).padding(bottom = 20.dp)) {
                    Text("BACK TO APPS")
                }
            } else Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) { CircularProgressIndicator() }
        } else {
            Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(bottom = 20.dp)) {
                when (tab) {
                    TAB_PERMISSIONS -> PermissionsTab(d, busy != null) { openAppInfo(context, d.packageName)?.let(notify) }
                    TAB_COMPONENTS -> ComponentsTab(d) { kind, row -> picked = ComponentRef(kind, row) }
                    else -> InfoTab(
                        d = d, root = root, busy = busy != null,
                        backupPath = backupPath, lastBackup = lastBackup,
                        onLaunch = {
                            if (!d.enabled) notify("${d.label} is disabled — unfreeze it first")
                            else launchPackage(context, d.packageName)?.let(notify)
                        },
                        onInfo = { openAppInfo(context, d.packageName)?.let(notify) },
                        onBackupDir = {
                            val dir = backupPath.trim()
                            run("Backup APKs", block = {
                                backupApks(context, d.packageName, dir, root?.available == true)
                            }, onOk = { lastBackup = it.message.substringAfter("→ ", it.message) })
                        },
                        onBackupApks = {
                            val dir = backupPath.trim()
                            run("Backup .apks", block = {
                                backupAsApks(context, d.packageName,
                                    apksBackupPath(dir, d.label, d.versionName), root?.available == true)
                            }, onOk = { lastBackup = it.message.substringAfter("→ ", it.message) })
                        },
                        onEditBackupDir = {
                            backupDraft = backupPath
                            backupOpen = true
                        },
                        onExtractApk = {
                            val dir = backupPath.trim()
                            run("Extract APK") {
                                extractApp(context, d.packageName, dir, root?.available == true)
                            }
                        },
                        onUninstall = { onUninstall(d.packageName) },
                        onShare = { shareApk(context, d.packageName)?.let(notify) },
                        onManage = { openAppInfo(context, d.packageName)?.let(notify) },
                        onRoot = { action ->
                            run(action.name.lowercase(Locale.US).replace('_', ' ')) {
                                rootAction(d.packageName, action)
                            }
                        },
                        onClear = { clearOpen = true }
                    )
                }
            }

            if (backupOpen) AlertDialog(
                onDismissRequest = { backupOpen = false },
                title = { Text("Backup folder", fontSize = 17.sp) },
                text = {
                    Column {
                        Text("Absolute folder for directory backups and the .apks bundle:",
                            fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        OutlinedTextField(value = backupDraft, onValueChange = { backupDraft = it },
                            singleLine = true, label = { Text("Folder path", fontSize = 12.sp) },
                            modifier = Modifier.fillMaxWidth().padding(top = 8.dp))
                        Text("The bundle is named <label>_<version>.apks; an existing name gets a (n) suffix.",
                            fontSize = 10.sp, lineHeight = 14.sp,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.padding(top = 6.dp))
                        if (root?.available != true) Text("Root is only needed when an installed APK can't be read.",
                            fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                            modifier = Modifier.padding(top = 6.dp))
                    }
                },
                confirmButton = {
                    TextButton(
                        enabled = backupDraft.trim().startsWith("/") && busy == null,
                        onClick = {
                            backupPath = backupDraft.trim()
                            backupOpen = false
                        }
                    ) { Text("USE FOLDER") }
                },
                dismissButton = { TextButton(onClick = { backupOpen = false }) { Text("CANCEL") } }
            )

            if (clearOpen) AlertDialog(
                onDismissRequest = { clearOpen = false },
                title = { Text("Clear app data?", fontSize = 17.sp) },
                text = { Text("${d.label} will lose accounts, settings and local files. This cannot be undone.",
                    fontSize = 12.sp, lineHeight = 17.sp) },
                confirmButton = {
                    TextButton(onClick = {
                        clearOpen = false
                        run("Clear data") { rootAction(d.packageName, RootAction.CLEAR_DATA) }
                    }) { Text("CLEAR") }
                },
                dismissButton = { TextButton(onClick = { clearOpen = false }) { Text("CANCEL") } }
            )

            picked?.let { ref ->
                val launchAction = {
                    launchActivity(context, d.packageName, ref.row.name)?.let(notify)
                    picked = null
                }
                ComponentDialog(
                    ref = ref, appEnabled = d.enabled, root = root, busy = busy != null,
                    onLaunch = launchAction.takeIf { ref.kind == "Activities" },
                    onToggle = { enable ->
                        picked = null
                        run(if (enable) "Enable component" else "Disable component") {
                            setComponentEnabled(d.packageName, ref.row.name, enable)
                        }
                    },
                    onDismiss = { picked = null }
                )
            }
        }
    }
}

@Composable
private fun InfoTab(
    d: AppDetail, root: RootStatus?, busy: Boolean, backupPath: String, lastBackup: String?,
    onLaunch: () -> Unit, onInfo: () -> Unit, onBackupDir: () -> Unit, onBackupApks: () -> Unit,
    onEditBackupDir: () -> Unit, onUninstall: () -> Unit, onShare: () -> Unit, onManage: () -> Unit,
    onExtractApk: () -> Unit, onRoot: (RootAction) -> Unit, onClear: () -> Unit
) {
    Row(Modifier.fillMaxWidth().padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
        AppIcon(d.packageName, d.label, 56.dp)
        Column(Modifier.weight(1f).padding(start = 14.dp)) {
            Text(d.label, fontSize = 19.sp, fontWeight = FontWeight.SemiBold, maxLines = 1,
                overflow = TextOverflow.Ellipsis)
            Text("${d.packageName} · v${d.versionName ?: "-"} (${d.versionCode})", fontSize = 10.sp,
                fontFamily = FontFamily.Monospace, color = MaterialTheme.colorScheme.onSurfaceVariant,
                maxLines = 1, overflow = TextOverflow.Ellipsis)
            Row(Modifier.padding(top = 4.dp)) {
                Badge(if (d.system) "SYSTEM" else "USER",
                    if (d.system) Ej.colors.warning else MaterialTheme.colorScheme.primary)
                if (!d.enabled) Badge("DISABLED", MaterialTheme.colorScheme.error)
                if (d.splitDirs.isNotEmpty()) Badge("${d.splitDirs.size + 1} APKS", MaterialTheme.colorScheme.tertiary)
            }
        }
    }
    SectionCard("Actions", note = "Extract APK writes the APK(s) to the Backup folder above. Uninstall opens the system prompt.") {
        ActionGrid(listOf(
            "Launch" to onLaunch, "App info" to onInfo,
            "Extract APK" to onExtractApk, "Share APK" to onShare,
            "Uninstall" to onUninstall, "Permissions" to onManage
        ), enabled = !busy)
    }
    SectionCard(
        "Backup",
        note = "Directory mode copies every base/split APK. .APKS mode writes splits/base.apk and " +
            "splits/split_*.apk into one ZIP for EJ's built-in Split Install screen. It is not a bundletool-signed " +
            ".apks (no toc.pb), so Play/bundletool may reject it."
    ) {
        FactRow("Folder", backupPath)
        FactRow("Bundle", Util.join(backupPath, apksBundleName(d.label, d.versionName)))
        ActionGrid(listOf(
            "BACKUP APKs" to onBackupDir,
            "BACKUP .APKS" to onBackupApks
        ), enabled = !busy)
        TextButton(enabled = !busy, onClick = onEditBackupDir,
            modifier = Modifier.padding(start = 8.dp)) {
            Text("CHANGE FOLDER", fontSize = 11.sp)
        }
        lastBackup?.let {
            Text("Last backup: $it", fontSize = 10.sp, lineHeight = 14.sp, maxLines = 3,
                overflow = TextOverflow.Ellipsis,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 4.dp))
        }
    }
    SectionCard("App info") {
        FactRow("Package", d.packageName)
        FactRow("Version", "${d.versionName ?: "-"} (${d.versionCode})")
        FactRow("UID", d.uid.toString())
        FactRow("Target SDK", sdkLabel(d.targetSdk))
        FactRow("Min SDK", sdkLabel(d.minSdk))
        FactRow("Kind", if (d.system) "System app" else "User app")
        FactRow("State", if (d.enabled) "Enabled" else "Disabled")
        FactRow("APK size", "${Util.humanSize(d.size)} · ${d.splitDirs.size + 1} file(s)")
        FactRow("First install", Util.fmtTime(d.installTime / 1000))
        FactRow("Last update", Util.fmtTime(d.updateTime / 1000))
        d.launchComponent?.let { FactRow("Launch intent", it) }
    }
    SectionCard("Paths & signature", note = "SHA-256 below is the signer certificate digest, not the APK hash.") {
        FactRow("Data dir", d.dataDir)
        FactRow("Base APK", d.sourceDir)
        if (d.splitDirs.isEmpty()) FactRow("Split APKs", "none")
        else d.splitDirs.forEachIndexed { i, path -> FactRow("Split ${i + 1}", path) }
        FactRow("SHA-256", d.signatureSha256 ?: "No signing certificate")
        d.signatureSubject?.let { FactRow("Subject", it) }
        FactRow("Signers", d.signerCount.toString())
    }
    SectionCard("Root actions", note = when {
        root == null -> "Checking whether su is available…"
        !root.available -> "su is not available (${root.detail}). Freeze, clear data and force stop need root, so these buttons are disabled."
        else -> "su is available. Commands run after the root prompt."
    }) {
        ActionGrid(listOf(
            (if (d.enabled) "Freeze" else "Unfreeze") to {
                onRoot(if (d.enabled) RootAction.FREEZE else RootAction.UNFREEZE)
            },
            "Force stop" to { onRoot(RootAction.FORCE_STOP) },
            "Clear data" to onClear
        ), enabled = root?.available == true && !busy)
    }
}

@Composable
private fun PermissionsTab(d: AppDetail, busy: Boolean, onManage: () -> Unit) {
    val granted = d.permissions.count { it.granted }
    val runtime = d.permissions.count { it.runtime }
    SectionCard("Permissions", note = "$granted of ${d.permissions.size} requested permissions are granted; " +
        "$runtime are runtime permissions. Android only lets grants be changed from system settings.") {
        TextButton(enabled = !busy, onClick = onManage) { Text("OPEN APP SETTINGS", fontSize = 11.sp) }
        if (d.permissions.isEmpty()) Text("This app requests no permissions.", fontSize = 12.sp,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp))
        d.permissions.take(PERMISSION_ROWS).forEach { p ->
            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 4.dp),
                verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text(p.name.removePrefix("android.permission."), fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    if (p.name.startsWith("android.permission.")) Text(p.name, fontSize = 9.sp,
                        maxLines = 1, overflow = TextOverflow.Ellipsis,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                if (p.runtime) Badge("RUNTIME", Ej.colors.warning)
                Text(if (p.granted) "GRANTED" else "DENIED", fontSize = 9.sp, fontFamily = FontFamily.Monospace,
                    color = if (p.granted) Ej.colors.success else MaterialTheme.colorScheme.error,
                    modifier = Modifier.padding(start = 6.dp))
            }
        }
        if (d.permissions.size > PERMISSION_ROWS) Text("Showing first $PERMISSION_ROWS of ${d.permissions.size}.",
            fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 6.dp))
    }
}

@Composable
private fun ComponentsTab(d: AppDetail, onPick: (String, ComponentRow) -> Unit) {
    val all = d.activities + d.services + d.receivers + d.providers
    SectionCard("Components", note = "${all.count { it.exported }} exported. Tap a component for launch " +
        "(activities only) and root enable/disable actions.") {
        FactRow("Activities", d.activities.size.toString())
        FactRow("Services", d.services.size.toString())
        FactRow("Receivers", d.receivers.size.toString())
        FactRow("Providers", d.providers.size.toString())
    }
    ComponentSection("Activities", d.activities, onPick)
    ComponentSection("Services", d.services, onPick)
    ComponentSection("Receivers", d.receivers, onPick)
    ComponentSection("Providers", d.providers, onPick)
}

@Composable
private fun ComponentSection(title: String, rows: List<ComponentRow>, onPick: (String, ComponentRow) -> Unit) {
    if (rows.isEmpty()) return
    SectionCard("$title (${rows.size})", note = if (rows.size > COMPONENT_ROWS) "Showing first $COMPONENT_ROWS." else null) {
        rows.take(COMPONENT_ROWS).forEach { row ->
            Row(Modifier.fillMaxWidth().clickable { onPick(title, row) }
                .padding(horizontal = 16.dp, vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text(row.name.substringAfterLast('.'), fontSize = 12.sp, fontFamily = FontFamily.Monospace,
                        maxLines = 1, overflow = TextOverflow.Ellipsis)
                    Text(row.name, fontSize = 9.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                        maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                if (row.exported) Badge("EXPORTED", Ej.colors.warning)
                else Badge("INTERNAL", MaterialTheme.colorScheme.onSurfaceVariant)
                if (!row.enabled) Badge("OFF", MaterialTheme.colorScheme.error)
            }
        }
    }
}

@Composable
private fun ComponentDialog(
    ref: ComponentRef, appEnabled: Boolean, root: RootStatus?, busy: Boolean,
    onLaunch: (() -> Unit)?, onToggle: (Boolean) -> Unit, onDismiss: () -> Unit
) {
    val row = ref.row
    val launch = onLaunch
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(ref.kind, fontSize = 17.sp) },
        text = {
            Column {
                Text(row.name, fontSize = 12.sp, fontFamily = FontFamily.Monospace)
                FactRow("Exported", if (row.exported) "Yes" else "No")
                FactRow("Enabled", if (row.enabled) "Yes" else "No")
                FactRow("Permission", row.permission ?: "none")
                if (ref.kind == "Activities" && row.exported) Text(
                    "Launching an exported activity directly can fail if it expects extras or a caller.",
                    fontSize = 10.sp, lineHeight = 14.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 6.dp))
                if (root?.available != true) Text("Enabling or disabling a component needs root.",
                    fontSize = 10.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 6.dp))
            }
        },
        confirmButton = {
            Row {
                if (ref.kind == "Activities" && row.exported && row.enabled && appEnabled && launch != null) {
                    TextButton(enabled = !busy, onClick = launch) { Text("LAUNCH") }
                }
                TextButton(enabled = root?.available == true && !busy, onClick = { onToggle(!row.enabled) }) {
                    Text(if (row.enabled) "DISABLE" else "ENABLE")
                }
            }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text("CLOSE") } }
    )
}
