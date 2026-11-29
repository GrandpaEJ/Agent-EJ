package org.agentej.android.ui

import android.content.Context
import android.graphics.Bitmap
import android.graphics.pdf.PdfRenderer
import android.os.ParcelFileDescriptor
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.TransformableState
import androidx.compose.foundation.gestures.rememberTransformableState
import androidx.compose.foundation.gestures.transformable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.pager.VerticalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowLeft
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextField
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.agentej.android.Target
import org.agentej.android.Util
import java.io.File
import java.io.IOException

private class PdfDoc(
    val renderer: PdfRenderer,
    val fd: ParcelFileDescriptor,
    val temp: String?,
    val size: Long,
    val count: Int,
    val lock: Any
) {
    /** Renderer, file descriptor and archive copy all go away together. */
    fun close() {
        synchronized(lock) { runCatching { renderer.close() } }
        runCatching { fd.close() }
        temp?.let { runCatching { File(it).delete() } }
    }
}

private fun safeName(name: String): String =
    name.map { if (it.isLetterOrDigit() || it == '.' || it == '_' || it == '-') it else '_' }
        .joinToString("").takeLast(96).ifEmpty { "document.pdf" }

/** Archive entries are copied to cacheDir and removed again on dispose. */
private fun openPdf(context: Context, t: Target): PdfDoc {
    val file = if (t.inArchive) {
        val archive = t.archive ?: throw IOException("No archive for ${t.name}")
        val dir = File(context.cacheDir, "pdf").apply { mkdirs() }
        val out = File(dir, "${System.nanoTime()}_${safeName(t.name)}")
        if (Native.extractEntry(archive, t.entry ?: t.name, out.path) != 0 || !out.isFile) {
            out.delete()
            throw IOException("Can't extract ${t.name} from the archive.")
        }
        out
    } else File(t.path)
    if (!file.isFile) throw IOException("File not found: ${file.path}")

    val fd = try {
        ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    } catch (e: Throwable) {
        if (t.inArchive) file.delete()
        throw e
    }
    var renderer: PdfRenderer? = null
    try {
        renderer = PdfRenderer(fd)
        val count = renderer.pageCount
        if (count <= 0) throw IOException("The PDF contains no readable pages.")
        return PdfDoc(renderer, fd, if (t.inArchive) file.path else null, file.length(), count, Any())
    } catch (e: Throwable) {
        runCatching { renderer?.close() }
        runCatching { fd.close() }
        if (t.inArchive) file.delete()
        throw e
    }
}

private fun pdfOpenError(e: Throwable): String {
    val msg = e.message.orEmpty()
    return when {
        msg.contains("password", true) || msg.contains("encrypt", true) ->
            "This PDF is encrypted. Password-protected PDFs are not supported."
        e is SecurityException -> "This PDF needs a password or the file permission was denied."
        e is java.io.FileNotFoundException -> "The PDF file could not be found."
        else -> "This PDF is corrupt or uses an unsupported format." +
            (msg.takeIf { it.isNotBlank() }?.let { " ($it)" } ?: "")
    }
}

/** ARGB_8888 is required by PdfRenderer; the pixel caps keep a page near 9 MB. */
private fun renderPage(doc: PdfDoc, index: Int, maxW: Int, maxH: Int): Bitmap =
    synchronized(doc.lock) {
        doc.renderer.openPage(index).use { page ->
            val pw = page.width.coerceAtLeast(1)
            val ph = page.height.coerceAtLeast(1)
            val s = minOf(maxW.toFloat() / pw, maxH.toFloat() / ph, 3f).coerceAtLeast(0.1f)
            val w = (pw * s).toInt().coerceIn(1, maxW)
            val h = (ph * s).toInt().coerceIn(1, maxH)
            val bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
            try {
                bmp.eraseColor(android.graphics.Color.WHITE)
                page.render(bmp, null, null, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY)
                bmp
            } catch (e: Throwable) {
                bmp.recycle()
                throw e
            }
        }
    }

@Composable
fun PdfScreen(t: Target, onBack: () -> Unit) {
    val cs = MaterialTheme.colorScheme
    val context = LocalContext.current
    val focus = LocalFocusManager.current
    val scope = rememberCoroutineScope()
    var doc by remember(t) { mutableStateOf<PdfDoc?>(null) }
    var error by remember(t) { mutableStateOf<String?>(null) }
    var loading by remember(t) { mutableStateOf(true) }
    var zoom by remember(t) { mutableFloatStateOf(1f) }
    var pan by remember(t) { mutableStateOf(Offset.Zero) }
    var jump by remember(t) { mutableStateOf("") }
    val dm = context.resources.displayMetrics
    val maxW = remember(t) { minOf(dm.widthPixels * 2, 1280).coerceAtLeast(320) }
    val maxH = remember(t) { minOf(dm.heightPixels * 2, 1800).coerceAtLeast(480) }
    val transform = rememberTransformableState { zoomChange, panChange, _ ->
        zoom = (zoom * zoomChange).coerceIn(1f, 4f)
        pan = if (zoom <= 1f) Offset.Zero else pan + panChange
    }

    LaunchedEffect(t) {
        loading = true
        error = null
        val opened = withContext(Dispatchers.IO) {
            val r = runCatching { openPdf(context, t) }
            if (!isActive) {
                r.getOrNull()?.close()
                null
            } else r
        } ?: return@LaunchedEffect
        loading = false
        opened.onSuccess { doc = it }.onFailure { error = pdfOpenError(it) }
    }

    DisposableEffect(t) { onDispose { doc?.close() } }

    val d = doc
    val pager = if (d != null) rememberPagerState(pageCount = { d.count }) else null
    val page = pager?.currentPage ?: 0

    LaunchedEffect(page) { pan = Offset.Zero }

    Column(Modifier.fillMaxSize().background(cs.background).safeDrawingPadding()) {
        EjTopBar(
            title = t.name,
            subtitle = d?.let {
                "PDF · ${it.count} page${if (it.count == 1) "" else "s"} · ${Util.humanSize(it.size)}"
            } ?: "PDF",
            leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
        ) {
            if (d != null) {
                TextButton(onClick = {
                    zoom = (zoom - 0.25f).coerceAtLeast(1f)
                    pan = Offset.Zero
                }) { Text("−", fontSize = 20.sp) }
                Text("${(zoom * 100).toInt()}%", fontSize = 10.sp, color = cs.onSurfaceVariant)
                TextButton(onClick = { zoom = (zoom + 0.25f).coerceAtMost(4f); pan = Offset.Zero }) {
                    Text("+", fontSize = 20.sp)
                }
            }
        }
        Box(Modifier.weight(1f).fillMaxWidth()) {
            when {
                d != null && pager != null -> VerticalPager(
                    state = pager,
                    modifier = Modifier.fillMaxSize(),
                    beyondViewportPageCount = 1
                ) { index -> PdfPage(d, index, maxW, maxH, zoom, pan, transform) }
                loading -> CircularProgressIndicator(Modifier.align(Alignment.Center))
                else -> EmptyState("Can't open this PDF", error ?: "The document could not be read.")
            }
        }
        if (d != null && pager != null) {
            val go = {
                val n = jump.toIntOrNull()
                if (n != null) {
                    focus.clearFocus()
                    scope.launch { pager.scrollToPage((n - 1).coerceIn(0, d.count - 1)) }
                    jump = ""
                }
            }
            Surface(color = cs.surface) {
                Row(
                    Modifier.fillMaxWidth().padding(horizontal = 6.dp, vertical = 2.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    IconBtn(
                        Icons.AutoMirrored.Filled.KeyboardArrowLeft, "Previous page",
                        enabled = page > 0
                    ) { scope.launch { pager.animateScrollToPage(page - 1) } }
                    Text(
                        "${page + 1} / ${d.count}",
                        fontSize = 11.sp, fontFamily = FontFamily.Monospace, color = cs.onSurface
                    )
                    IconBtn(
                        Icons.AutoMirrored.Filled.KeyboardArrowRight, "Next page",
                        enabled = page < d.count - 1
                    ) { scope.launch { pager.animateScrollToPage(page + 1) } }
                    Spacer(Modifier.weight(1f))
                    TextField(
                        value = jump,
                        onValueChange = { jump = it.filter(Char::isDigit).take(6) },
                        singleLine = true,
                        placeholder = { Text("Page", fontSize = 11.sp) },
                        keyboardOptions = KeyboardOptions(
                            keyboardType = KeyboardType.Number, imeAction = ImeAction.Go
                        ),
                        keyboardActions = KeyboardActions(onGo = { go() }),
                        colors = TextFieldDefaults.colors(
                            focusedContainerColor = cs.surface,
                            unfocusedContainerColor = cs.surface,
                            focusedIndicatorColor = Color.Transparent,
                            unfocusedIndicatorColor = Color.Transparent
                        ),
                        modifier = Modifier.width(72.dp)
                    )
                    TextButton(onClick = { go() }) { Text("GO", fontSize = 11.sp) }
                }
            }
        }
    }
}

@Composable
private fun PdfPage(
    doc: PdfDoc,
    index: Int,
    maxW: Int,
    maxH: Int,
    zoom: Float,
    pan: Offset,
    transform: TransformableState
) {
    val cs = MaterialTheme.colorScheme
    var bitmap by remember(doc, index) { mutableStateOf<Bitmap?>(null) }
    var failure by remember(doc, index) { mutableStateOf<String?>(null) }

    LaunchedEffect(doc, index, maxW, maxH) {
        val result = withContext(Dispatchers.IO) {
            runCatching { renderPage(doc, index, maxW, maxH) }
                .also { if (!isActive) it.getOrNull()?.recycle() }
        }
        result.onSuccess { bitmap = it }
            .onFailure { failure = it.message ?: "Page ${index + 1} could not be rendered." }
    }
    DisposableEffect(doc, index) {
        onDispose {
            bitmap?.recycle()
            bitmap = null
        }
    }

    Box(
        Modifier.fillMaxSize().background(cs.surfaceContainerLowest),
        contentAlignment = Alignment.Center
    ) {
        val bmp = bitmap
        val image = remember(bmp) { bmp?.asImageBitmap() }
        when {
            image != null -> Image(
                image,
                contentDescription = "Page ${index + 1}",
                contentScale = ContentScale.Fit,
                modifier = Modifier.fillMaxSize()
                    .transformable(transform, enabled = zoom > 1f)
                    .graphicsLayer(
                        scaleX = zoom, scaleY = zoom,
                        translationX = pan.x, translationY = pan.y
                    )
            )
            failure != null -> EmptyState("Can't render page ${index + 1}", failure ?: "")
            else -> CircularProgressIndicator()
        }
    }
}
