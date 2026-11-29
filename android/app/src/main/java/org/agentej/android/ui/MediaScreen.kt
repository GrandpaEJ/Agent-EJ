package org.agentej.android.ui

import android.content.Context
import android.media.MediaPlayer
import android.widget.MediaController
import android.widget.VideoView
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.addPathNodes
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.withContext
import org.agentej.android.FileKind
import org.agentej.android.Native
import org.agentej.android.Target
import org.agentej.android.Util
import java.io.File
import java.util.Locale

private const val SEEK_MS = 10_000L
/** A playable file: [path] is already local (extracted to cache when inside an archive). */
private data class MediaSource(val path: String, val size: Long, val temp: Boolean)
private fun safeName(name: String): String = name.map { if (it.isLetterOrDigit() || it == '.' || it == '_' || it == '-') it else '_' }.joinToString("").takeLast(96).ifEmpty { "media" }

/** Archive entries are copied to cacheDir; nothing is written beside the archive. */
private fun prepareSource(context: Context, t: Target): MediaSource {
    if (t.inArchive) {
        val archive = t.archive ?: throw IllegalArgumentException("No archive for ${t.name}")
        val dir = File(context.cacheDir, "media").apply { mkdirs() }
        val out = File(dir, "${System.nanoTime()}_${safeName(t.name)}")
        if (Native.extractEntry(archive, t.entry ?: t.name, out.path) != 0 || !out.isFile) {
            out.delete()
            throw IllegalStateException("Can't extract ${t.name} from the archive.")
        }
        return MediaSource(out.path, out.length(), true)
    }
    val file = File(t.path)
    if (!file.isFile) throw IllegalStateException("File not found: ${t.path}")
    return MediaSource(file.path, file.length(), false)
}

/** MediaPlayer error codes, including the platform-specific `extra` values. */
private fun mediaError(what: Int, extra: Int): String {
    val reason = when {
        what == MediaPlayer.MEDIA_ERROR_SERVER_DIED -> "the media server stopped"
        extra == MediaPlayer.MEDIA_ERROR_IO -> "I/O error"
        extra == MediaPlayer.MEDIA_ERROR_MALFORMED -> "malformed stream"
        extra == MediaPlayer.MEDIA_ERROR_UNSUPPORTED -> "unsupported codec or container"
        extra == MediaPlayer.MEDIA_ERROR_TIMED_OUT -> "operation timed out"
        else -> "error $what/$extra"
    }
    return "Playback failed: $reason. The file may be damaged or use a codec this device lacks."
}
private fun clock(ms: Long): String {
    val s = ms.coerceAtLeast(0L) / 1000
    return if (s >= 3600) String.format(Locale.US, "%d:%02d:%02d", s / 3600, (s % 3600) / 60, s % 60)
    else String.format(Locale.US, "%d:%02d", s / 60, s % 60)
}
private val PlayGlyph: ImageVector by lazy {
    ImageVector.Builder("play", 24.dp, 24.dp, 24f, 24f).addPath(addPathNodes("M8,5v14l11,-7z"), fill = SolidColor(Color.Black)).build()
}
private val PauseGlyph: ImageVector by lazy {
    ImageVector.Builder("pause", 24.dp, 24.dp, 24f, 24f).addPath(addPathNodes("M6,19h4V5H6v14zM14,5v14h4V5h-4z"), fill = SolidColor(Color.Black)).build()
}

/** Audio and video share one transport: seek, 10-second skips, play/pause and loop. */
@Composable
fun MediaScreen(t: Target, onBack: () -> Unit) {
    val context = LocalContext.current
    val video = t.kind == FileKind.VIDEO
    var source by remember(t) { mutableStateOf<MediaSource?>(null) }
    var error by remember(t) { mutableStateOf<String?>(null) }
    var loading by remember(t) { mutableStateOf(true) }

    LaunchedEffect(t) {
        loading = true
        error = null
        val result = withContext(Dispatchers.IO) {
            val opened = runCatching { prepareSource(context, t) }
            if (!isActive) {
                opened.getOrNull()?.takeIf { it.temp }?.let { File(it.path).delete() }
                null
            } else opened
        } ?: return@LaunchedEffect
        loading = false
        result.onSuccess { source = it }.onFailure { error = it.message ?: "The file could not be prepared." }
    }
    DisposableEffect(t) {
        onDispose { source?.takeIf { it.temp }?.let { runCatching { File(it.path).delete() } } }
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background).safeDrawingPadding()) {
        EjTopBar(
            title = t.name,
            subtitle = buildString {
                append(if (video) "Video" else "Audio")
                source?.let { append(" · ${Util.humanSize(it.size)}") }
                val ext = Util.ext(t.name).uppercase(Locale.US)
                if (ext.isNotEmpty()) append(" · $ext")
            },
            leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
        )
        Box(Modifier.weight(1f).fillMaxWidth()) {
            val src = source
            when {
                src != null -> Player(t, src, video)
                loading -> CircularProgressIndicator(Modifier.align(Alignment.Center))
                else -> EmptyState("Can't play this file", error ?: "The file could not be prepared.")
            }
        }
    }
}

@Composable
private fun Player(t: Target, src: MediaSource, video: Boolean) {
    val cs = MaterialTheme.colorScheme
    val audio = remember { if (video) null else MediaPlayer() }
    var view by remember { mutableStateOf<VideoView?>(null) }
    var videoPlayer by remember { mutableStateOf<MediaPlayer?>(null) }
    var prepared by remember { mutableStateOf(false) }
    var playing by remember { mutableStateOf(false) }
    var position by remember { mutableLongStateOf(0L) }
    var duration by remember { mutableLongStateOf(0L) }
    var loop by remember { mutableStateOf(false) }
    var error by remember { mutableStateOf<String?>(null) }
    val host = LocalView.current

    if (video) DisposableEffect(host) { host.keepScreenOn = true; onDispose { host.keepScreenOn = false } }
    LaunchedEffect(src.path) {
        val p = audio ?: return@LaunchedEffect
        runCatching {
            p.setDataSource(src.path)
            p.setOnPreparedListener { mp ->
                duration = mp.duration.coerceAtLeast(0).toLong()
                mp.isLooping = loop
                prepared = true
                playing = runCatching { mp.start() }.isSuccess
            }
            p.setOnErrorListener { _, what, extra -> error = mediaError(what, extra); playing = false; true }
            p.prepareAsync()
        }.onFailure { error = "Can't open this audio: ${it.message ?: it::class.java.simpleName}" }
    }
    LaunchedEffect(loop) { runCatching { audio?.isLooping = loop }; runCatching { videoPlayer?.isLooping = loop } }
    // One poller keeps the VideoView's own MediaController in sync with our buttons.
    LaunchedEffect(prepared) {
        while (prepared) {
            val v = view
            if (v != null) {
                playing = v.isPlaying
                position = v.currentPosition.coerceAtLeast(0).toLong()
                if (duration <= 0) duration = v.duration.coerceAtLeast(0).toLong()
            } else audio?.let { p ->
                playing = runCatching { p.isPlaying }.getOrDefault(playing)
                position = runCatching { p.currentPosition.toLong() }.getOrDefault(position)
                if (duration <= 0) duration = runCatching { p.duration.toLong() }.getOrDefault(duration)
            }
            delay(250)
        }
    }
    DisposableEffect(Unit) {
        onDispose {
            runCatching { view?.stopPlayback() }
            view?.setMediaController(null)
            audio?.let { runCatching { it.stop() }; runCatching { it.reset() }; runCatching { it.release() } }
        }
    }
    Column(Modifier.fillMaxSize()) {
        Box(
            Modifier.weight(1f).fillMaxWidth().background(if (video) Color.Black else cs.background),
            contentAlignment = Alignment.Center
        ) {
            if (video) {
                AndroidView(
                    factory = { ctx ->
                        VideoView(ctx).also { v ->
                            val controls = MediaController(ctx)
                            controls.setAnchorView(v)
                            v.setMediaController(controls)
                            v.setVideoPath(src.path)
                            v.setOnPreparedListener { mp ->
                                videoPlayer = mp
                                mp.isLooping = loop
                                duration = mp.duration.coerceAtLeast(0).toLong()
                                prepared = true
                                playing = runCatching { v.start() }.isSuccess
                            }
                            v.setOnErrorListener { _, what, extra -> error = mediaError(what, extra); playing = false; true }
                            view = v
                        }
                    },
                    modifier = Modifier.fillMaxSize()
                )
                if (!prepared && error == null) CircularProgressIndicator(color = Color.White)
            } else {
                Column(
                    Modifier.padding(24.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center
                ) {
                    FileTile(t.name, false, size = 96.dp)
                    Spacer(Modifier.height(18.dp))
                    Text(
                        "${Util.ext(t.name).uppercase(Locale.US)} AUDIO · ${Util.humanSize(src.size)}",
                        fontSize = 12.sp, color = cs.onSurfaceVariant
                    )
                }
            }
        }
        Transport(
            position = position, duration = duration, playing = playing,
            enabled = prepared && error == null, loop = loop,
            detail = "${Util.ext(t.name).uppercase(Locale.US)} ${if (video) "video" else "audio"} · ${Util.humanSize(src.size)}",
            error = error,
            onPlayPause = {
                val v = view
                val p = audio
                val atEnd = duration > 0 && position >= duration - 250
                if (v != null) {
                    if (v.isPlaying) { if (runCatching { v.pause() }.isSuccess) playing = false } else {
                        if (atEnd) { v.seekTo(0); position = 0 }
                        if (runCatching { v.start() }.isSuccess) playing = true
                    }
                } else if (p != null) {
                    if (playing) {
                        position = runCatching { p.currentPosition.toLong() }.getOrDefault(position)
                        if (runCatching { p.pause() }.isSuccess) playing = false
                    } else {
                        if (atEnd) { runCatching { p.seekTo(0) }; position = 0 }
                        if (runCatching { p.start() }.isSuccess) playing = true
                    }
                }
            },
            onSeek = { ms -> view?.seekTo(ms.toInt()) ?: audio?.seekTo(ms.toInt()); position = ms },
            onSkip = { delta ->
                val target = (position + delta).coerceIn(0L, duration.coerceAtLeast(0L))
                view?.seekTo(target.toInt()) ?: audio?.seekTo(target.toInt())
                position = target
            },
            onLoop = { loop = !loop },
            modifier = Modifier.fillMaxWidth().background(if (video) cs.surface else cs.background)
                .padding(horizontal = 18.dp, vertical = 8.dp)
        )
    }
}

@Composable
private fun Transport(
    position: Long,
    duration: Long,
    playing: Boolean,
    enabled: Boolean,
    loop: Boolean,
    detail: String,
    error: String?,
    onPlayPause: () -> Unit,
    onSeek: (Long) -> Unit,
    onSkip: (Long) -> Unit,
    onLoop: () -> Unit,
    modifier: Modifier = Modifier
) {
    val cs = MaterialTheme.colorScheme
    var scrub by remember { mutableStateOf<Float?>(null) }
    val max = duration.coerceAtLeast(1L).toFloat()
    Column(modifier) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(clock(position), fontSize = 10.sp, fontFamily = FontFamily.Monospace, color = cs.onSurfaceVariant)
            Slider(
                value = (scrub ?: position.toFloat()).coerceIn(0f, max),
                onValueChange = { scrub = it },
                onValueChangeFinished = {
                    scrub?.let { onSeek(it.toLong()) }
                    scrub = null
                },
                valueRange = 0f..max,
                enabled = enabled && duration > 0,
                modifier = Modifier.weight(1f).padding(horizontal = 8.dp)
            )
            Text(clock(duration), fontSize = 10.sp, fontFamily = FontFamily.Monospace, color = cs.onSurfaceVariant)
        }
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            TextButton(onClick = { onSkip(-SEEK_MS) }, enabled = enabled) { Text("−10 s", fontSize = 12.sp) }
            Spacer(Modifier.weight(1f))
            FilledIconButton(onClick = onPlayPause, enabled = enabled, modifier = Modifier.size(58.dp)) {
                Icon(
                    if (playing) PauseGlyph else PlayGlyph,
                    contentDescription = if (playing) "Pause" else "Play",
                    modifier = Modifier.size(30.dp)
                )
            }
            Spacer(Modifier.weight(1f))
            TextButton(onClick = { onSkip(SEEK_MS) }, enabled = enabled) { Text("+10 s", fontSize = 12.sp) }
            IconBtn(
                Icons.Filled.Refresh,
                if (loop) "Loop on" else "Loop off",
                enabled = enabled,
                tint = if (loop) cs.primary else cs.onSurfaceVariant,
                onClick = onLoop
            )
        }
        Text(
            detail, fontSize = 10.sp, color = cs.onSurfaceVariant, maxLines = 1,
            overflow = TextOverflow.Ellipsis, modifier = Modifier.fillMaxWidth().padding(top = 2.dp)
        )
        if (error != null) Text(
            error, fontSize = 11.sp, lineHeight = 15.sp, color = cs.error,
            modifier = Modifier.padding(top = 4.dp)
        )
    }
}
