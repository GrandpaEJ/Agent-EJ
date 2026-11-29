package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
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
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.agentej.android.Target

private const val SYMBOL_LIMIT = 20_000
private const val SYMBOL_ROWS = 2_000

private val SECTION_COLS = listOf(
    "NAME" to 0.36f, "TYPE" to 0.15f, "ADDR" to 0.22f, "SIZE" to 0.15f, "FLAGS" to 0.12f
)
private val SYMBOL_COLS = listOf(
    "VALUE" to 0.27f, "SIZE" to 0.09f, "TYPE" to 0.11f, "BIND" to 0.12f, "NAME" to 0.41f
)

private data class ElfSection(
    val idx: String, val name: String, val type: String,
    val addr: String, val offset: String, val size: String, val flags: String
)

private data class ElfSymbol(val bind: String, val type: String, val value: String, val size: String, val name: String)

private class ElfData(
    val report: String, val sections: List<ElfSection>, val symbols: List<ElfSymbol>,
    val symbolCount: Int, val needed: List<String>, val capped: Boolean
)

/** "idx\tname\ttype\taddr\toffset\tsize\tflags"; malformed lines are dropped. */
private fun parseSection(line: String): ElfSection? {
    val p = line.split('\t', limit = 7)
    if (p.size < 6) return null
    return ElfSection(p[0], p[1], sectionType(p[2]), p[3], p[4], p[5], p.getOrElse(6) { "" })
}

/** The JNI passes sh_type as a decimal; show the usual names where they exist. */
private val SECTION_TYPES = mapOf(
    "1" to "PROGBITS", "2" to "SYMTAB", "3" to "STRTAB", "6" to "DYNAMIC", "8" to "NOBITS",
    "9" to "REL", "11" to "DYNSYM", "14" to "INIT_ARRAY", "15" to "FINI_ARRAY", "17" to "GROUP"
)

private fun sectionType(raw: String) = SECTION_TYPES[raw] ?: raw

/** "bind\ttype\tvalue\tsize\tname"; malformed lines are dropped. */
private fun parseSymbol(line: String): ElfSymbol? {
    val p = line.split('\t', limit = 5)
    if (p.size < 5) return null
    return ElfSymbol(p[0], p[1], p[2], p[3], p[4])
}

private fun failureText(e: Throwable): String =
    e.message?.lineSequence()?.firstOrNull()?.takeIf { it.isNotBlank() } ?: e::class.java.simpleName

/** Native ELF report, section table, symbol table and DT_NEEDED, read on the IO dispatcher. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun ElfScreen(t: Target, onBack: () -> Unit) {
    val cs = MaterialTheme.colorScheme
    val snack = remember { SnackbarHostState() }
    val source = t.archive ?: t.path
    val entry = t.entry?.takeIf { it.isNotEmpty() }
    var tab by rememberSaveable { mutableIntStateOf(0) }
    var query by rememberSaveable { mutableStateOf("") }
    var data by remember { mutableStateOf<ElfData?>(null) }
    var error by remember { mutableStateOf<String?>(null) }
    var loading by remember { mutableStateOf(true) }
    var reload by remember { mutableIntStateOf(0) }

    LaunchedEffect(t, reload) {
        loading = true
        error = null
        val res = withContext(Dispatchers.IO) {
            runCatching {
                val report = Native.elfReport(source, entry)
                val sections = Native.elfSections(source, entry)?.mapNotNull(::parseSection).orEmpty()
                val raw = Native.elfSymbols(source, entry, SYMBOL_LIMIT)?.toList().orEmpty()
                ElfData(
                    report, sections, raw.mapNotNull(::parseSymbol), raw.size,
                    Native.elfNeeded(source, entry)?.toList().orEmpty(), raw.size >= SYMBOL_LIMIT
                )
            }
        }
        loading = false
        val loaded = res.getOrNull()
        if (loaded != null) {
            data = loaded
        } else {
            val msg = failureText(res.exceptionOrNull() ?: RuntimeException("unknown error"))
            if (data == null) error = msg else snack.showSnackbar("Reload failed: $msg")
        }
    }

    Box(Modifier.fillMaxSize().background(cs.background).safeDrawingPadding()) {
        Column(Modifier.fillMaxSize()) {
            Surface(color = cs.surface) {
                Column(Modifier.fillMaxWidth()) {
                    EjTopBar(
                        title = t.name, subtitle = "ELF · ${entry ?: t.path}",
                        leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
                    ) {
                        IconBtn(Icons.Filled.Refresh, "Reload", enabled = !loading) { reload++ }
                    }
                    val d = data
                    TabRow(selectedTabIndex = tab, containerColor = cs.surface) {
                        listOf(
                            "Info", "Sections", "Symbols (${d?.symbolCount ?: 0})", "Needed (${d?.needed?.size ?: 0})"
                        ).forEachIndexed { i, label ->
                            Tab(selected = tab == i, onClick = { tab = i }, text = { Text(label, fontSize = 11.sp) })
                        }
                    }
                }
            }
            if (loading) LinearProgressIndicator(Modifier.fillMaxWidth())
            else HorizontalDivider(color = cs.outlineVariant)

            Box(Modifier.weight(1f).fillMaxWidth()) {
                val d = data
                when {
                    d == null && error != null -> ErrorPane(error.orEmpty()) { reload++ }
                    d == null -> EmptyState(
                        if (loading) "Reading ELF…" else "Not an ELF",
                        if (loading) "" else "No readable ELF header was found in this file."
                    )
                    tab == 0 -> InfoTab(d.report)
                    tab == 1 -> SectionsTab(d.sections)
                    tab == 2 -> SymbolsTab(d, query, onQuery = { query = it })
                    else -> NeededTab(d.needed)
                }
            }
        }
        SnackbarHost(snack, Modifier.align(Alignment.BottomCenter))
    }
}

@Composable
private fun ErrorPane(message: String, onRetry: () -> Unit) {
    Column(Modifier.fillMaxSize()) {
        EmptyState("Can't read this ELF", message, Modifier.weight(1f))
        TextButton(onClick = onRetry, modifier = Modifier.align(Alignment.CenterHorizontally).padding(bottom = 24.dp)) {
            Text("RETRY")
        }
    }
}

@Composable
private fun InfoTab(report: String) {
    if (report.isBlank()) {
        EmptyState("Not an ELF", "No ELF header, section table or program headers were found in this file.")
        return
    }
    SelectionContainer {
        Box(
            Modifier.fillMaxSize().padding(horizontal = 12.dp, vertical = 10.dp)
                .verticalScroll(rememberScrollState()).horizontalScroll(rememberScrollState())
        ) {
            Text(
                report, fontFamily = FontFamily.Monospace, fontSize = 11.sp, lineHeight = 16.sp,
                color = MaterialTheme.colorScheme.onSurface
            )
        }
    }
}

@Composable
private fun SectionsTab(sections: List<ElfSection>) {
    if (sections.isEmpty()) {
        EmptyState("No sections", "This ELF has no readable section table (stripped or sectionless).")
        return
    }
    LazyColumn(Modifier.fillMaxSize()) {
        item { TableHeader(SECTION_COLS) }
        itemsIndexed(sections, key = { i, s -> "$i:${s.idx}" }) { _, s -> SectionRow(s) }
    }
}

@Composable
private fun SectionRow(s: ElfSection) {
    val cs = MaterialTheme.colorScheme
    Row(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 5.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(s.name.ifEmpty { "section ${s.idx}" }, Modifier.weight(0.36f), fontSize = 11.sp,
            fontFamily = FontFamily.Monospace, color = sectionColor(s.name), maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.type, Modifier.weight(0.15f), fontSize = 9.sp, fontFamily = FontFamily.Monospace,
            color = cs.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.addr, Modifier.weight(0.22f), fontSize = 9.sp, fontFamily = FontFamily.Monospace,
            color = cs.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.size, Modifier.weight(0.15f), fontSize = 9.sp, fontFamily = FontFamily.Monospace,
            color = cs.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.flags, Modifier.weight(0.12f), fontSize = 9.sp, fontFamily = FontFamily.Monospace,
            color = Ej.colors.gutter, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

@Composable
private fun sectionColor(name: String): Color {
    val p = Ej.colors
    return when (name) {
        ".text" -> p.synKeyword
        ".data" -> p.synString
        ".rodata" -> p.synType
        ".dynsym", ".symtab" -> p.synDirective
        else -> MaterialTheme.colorScheme.onSurface
    }
}

@Composable
private fun TableHeader(cols: List<Pair<String, Float>>) {
    Row(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 6.dp)) {
        cols.forEach { (label, weight) ->
            Text(
                label, Modifier.weight(weight), fontSize = 9.sp, fontFamily = FontFamily.Monospace,
                color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis
            )
        }
    }
}

@Composable
private fun SymbolsTab(d: ElfData, query: String, onQuery: (String) -> Unit) {
    val cs = MaterialTheme.colorScheme
    val filtered = remember(query, d.symbols) {
        val q = query.trim()
        if (q.isEmpty()) d.symbols else d.symbols.filter {
            it.name.contains(q, ignoreCase = true) ||
                it.type.contains(q, ignoreCase = true) ||
                it.bind.contains(q, ignoreCase = true)
        }
    }
    val shown = remember(filtered) { filtered.take(SYMBOL_ROWS) }

    Column(Modifier.fillMaxSize()) {
        TextField(
            value = query, onValueChange = onQuery, singleLine = true,
            placeholder = { Text("Filter by name, type or binding", fontSize = 13.sp) },
            colors = TextFieldDefaults.colors(
                focusedContainerColor = cs.surface, unfocusedContainerColor = cs.surface,
                focusedIndicatorColor = Color.Transparent, unfocusedIndicatorColor = Color.Transparent
            ),
            modifier = Modifier.fillMaxWidth()
        )
        Text(
            buildString {
                append("${shown.size} of ${filtered.size} shown · ${d.symbolCount} loaded")
                if (d.capped) append(" · capped at $SYMBOL_LIMIT")
            },
            fontSize = 10.sp, color = cs.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 6.dp)
        )
        when {
            d.symbols.isEmpty() ->
                EmptyState("No symbols", "This ELF has no dynamic or static symbol table.", Modifier.weight(1f))
            filtered.isEmpty() ->
                EmptyState("No match", "No symbol name, type or binding contains \"$query\".", Modifier.weight(1f))
            else -> {
                TableHeader(SYMBOL_COLS)
                LazyColumn(Modifier.fillMaxWidth().weight(1f)) {
                    itemsIndexed(shown, key = { i, s -> "$i:${s.value}:${s.name}" }) { _, s -> SymbolRow(s) }
                }
            }
        }
    }
}

@Composable
private fun SymbolRow(s: ElfSymbol) {
    val cs = MaterialTheme.colorScheme
    Row(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(s.value, Modifier.weight(0.27f), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
            color = cs.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.size, Modifier.weight(0.09f), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
            color = cs.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.type, Modifier.weight(0.11f), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
            color = Ej.colors.synDirective, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.bind, Modifier.weight(0.12f), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
            color = Ej.colors.synType, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(s.name.ifEmpty { "(unnamed)" }, Modifier.weight(0.41f), fontSize = 10.sp, fontFamily = FontFamily.Monospace,
            color = cs.onSurface, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

@Composable
private fun NeededTab(needed: List<String>) {
    if (needed.isEmpty()) {
        EmptyState("No DT_NEEDED", "This ELF declares no shared-library dependencies.")
        return
    }
    val cs = MaterialTheme.colorScheme
    LazyColumn(Modifier.fillMaxSize()) {
        itemsIndexed(needed, key = { i, lib -> "$i:$lib" }) { i, lib ->
            Row(
                Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 7.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("${i + 1}", fontSize = 9.sp, color = cs.onSurfaceVariant, modifier = Modifier.padding(end = 12.dp))
                Text(
                    lib, fontSize = 12.sp, fontFamily = FontFamily.Monospace, color = cs.onSurface,
                    maxLines = 1, overflow = TextOverflow.Ellipsis
                )
            }
        }
    }
}
