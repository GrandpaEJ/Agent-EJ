package org.agentej.android

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageInfo
import android.content.pm.PackageInstaller
import android.os.Build
import android.os.SystemClock
import java.io.File
import java.io.FileInputStream
import java.io.IOException
import java.util.Locale
import java.util.UUID
import kotlin.coroutines.coroutineContext
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

/** One APK taking part in a split install. [splitName] is null for the base. */
data class SplitApk(
    val file: File,
    val isBase: Boolean,
    val packageName: String?,
    val splitName: String?,
    val label: String?,
    val size: Long
) {
    val name: String get() = file.name
}

/** A validated base + split set, either on disk or extracted to [tempDir]. */
data class SplitSet(
    val source: String,
    val packageName: String,
    val label: String,
    val versionName: String?,
    val versionCode: Long,
    val minSdk: Int,
    val targetSdk: Int,
    val base: SplitApk,
    val splits: List<SplitApk>,
    val abis: List<String>,
    val languages: List<String>,
    val otherConfigs: List<String>,
    val unreadable: List<String>,
    val tempDir: String?
) {
    val apks: List<SplitApk> get() = listOf(base) + splits
    val totalBytes: Long get() = apks.sumOf { it.size }
}

/** Copy progress; delivered on the worker thread, the caller posts to main. */
data class SplitProgress(
    val index: Int,
    val count: Int,
    val copied: Long,
    val total: Long,
    val fileName: String
)

/** One PackageInstaller broadcast. [pendingIntent] is non-null only for STATUS_PENDING_USER_ACTION. */
data class SplitStatus(
    val code: Int,
    val sessionId: Int,
    val message: String?,
    val pendingIntent: Intent?
) {
    val label: String
        get() = when (code) {
            PackageInstaller.STATUS_SUCCESS -> "STATUS_SUCCESS"
            PackageInstaller.STATUS_FAILURE -> "STATUS_FAILURE"
            PackageInstaller.STATUS_FAILURE_ABORTED -> "STATUS_FAILURE_ABORTED"
            PackageInstaller.STATUS_FAILURE_BLOCKED -> "STATUS_FAILURE_BLOCKED"
            PackageInstaller.STATUS_FAILURE_CONFLICT -> "STATUS_FAILURE_CONFLICT"
            PackageInstaller.STATUS_FAILURE_INCOMPATIBLE -> "STATUS_FAILURE_INCOMPATIBLE"
            PackageInstaller.STATUS_FAILURE_INVALID -> "STATUS_FAILURE_INVALID"
            PackageInstaller.STATUS_FAILURE_STORAGE -> "STATUS_FAILURE_STORAGE"
            PackageInstaller.STATUS_FAILURE_TIMEOUT -> "STATUS_FAILURE_TIMEOUT"
            PackageInstaller.STATUS_PENDING_USER_ACTION -> "STATUS_PENDING_USER_ACTION"
            else -> "STATUS_$code"
        }
}

/**
 * Scans a folder or archive for a base APK and its splits, then streams every
 * file into one PackageInstaller session. Blocking scan calls belong on IO;
 * [install] is suspending and only touches IO internally.
 *
 * The receiver is registered for this screen's lifetime and must be closed.
 */
class SplitInstaller(context: Context) {
    private val app = context.applicationContext
    private val pm = app.packageManager
    private val installer = pm.packageInstaller

    /** A per-installer random action makes the callback unique and hard to spoof. */
    val resultAction = "${app.packageName}.SPLIT_INSTALL_RESULT.${UUID.randomUUID()}"

    @Volatile
    private var sessionId = -1
    private var receiver: BroadcastReceiver? = null
    private var listener: ((SplitStatus) -> Unit)? = null

    /** Registers the STATUS_* receiver; API 33+ uses RECEIVER_NOT_EXPORTED. */
    @Suppress("UnspecifiedRegisterReceiverFlag")
    fun register(onStatus: (SplitStatus) -> Unit) {
        listener = onStatus
        if (receiver != null) return
        val r = object : BroadcastReceiver() {
            override fun onReceive(context: Context?, intent: Intent?) {
                intent ?: return
                if (intent.action != resultAction) return
                val sid = intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, -1)
                if (sessionId < 0 || sid != sessionId) return
                @Suppress("DEPRECATION")
                val next = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT)
                listener?.invoke(
                    SplitStatus(
                        code = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, Int.MIN_VALUE),
                        sessionId = sid,
                        message = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE),
                        pendingIntent = next
                    )
                )
            }
        }
        val filter = IntentFilter(resultAction)
        if (Build.VERSION.SDK_INT >= 33) {
            app.registerReceiver(r, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            app.registerReceiver(r, filter)
        }
        receiver = r
    }

    fun close() {
        receiver?.let { runCatching { app.unregisterReceiver(it) } }
        receiver = null
        listener = null
    }

    /** Abandon is deliberately best-effort: the platform may already own the session. */
    fun abandon(id: Int) {
        if (id >= 0) runCatching { installer.abandonSession(id) }
    }

    /** Ignore late results from the previous session (for example while rescanning). */
    fun forgetSession() {
        sessionId = -1
    }

    /**
     * Resolves [rawPath] to a base + splits. A `.apk` is a one-file set; a
     * folder is scanned recursively; anything else is treated as an archive
     * and extracted to cache with libejcore. Call on Dispatchers.IO.
     */
    fun scan(rawPath: String): SplitSet {
        val path = rawPath.trim()
        if (path.isEmpty()) throw IOException("Enter an absolute path")
        if (!path.startsWith("/")) throw IOException("Use an absolute path (it must start with /).")
        if (Util.splitArchive(path) != null) {
            throw IOException("That path is inside an archive. Enter the .apks/.xapk/.zip file itself.")
        }
        val stat = Native.statPath(path).split('\t')
        if (stat.getOrNull(0) == "-1") throw IOException("Not found: $path")
        if (stat.getOrNull(3) == "0") throw IOException("No read permission: $path")
        val isDir = stat.getOrNull(0) == "1"
        if (isDir) {
            val files = collectApks(path, archive = false)
            if (files.isEmpty()) throw IOException("No .apk files under $path")
            return buildSet(path, files, null)
        }
        if (path.endsWith(".apk", ignoreCase = true)) return buildSet(path, listOf(File(path)), null)
        return fromArchive(path)
    }

    private fun fromArchive(path: String): SplitSet {
        val entries = Native.zipEntries(path)
            ?: throw IOException("Not a readable APK or ZIP archive: $path")
        if (entries.any { unsafeEntry(it.substringBefore('\t')) }) {
            throw IOException("Refusing archive with unsafe paths ('..' or an absolute entry).")
        }
        val temp = File(app.cacheDir, "split-install-${System.currentTimeMillis()}")
        Native.mkdirs(temp.absolutePath)
        try {
            if (Native.extractAll(path, temp.absolutePath) != 0) {
                throw IOException("Native.extractAll failed (rc != 0); the archive may be corrupt or ZIP64.")
            }
            val splitsDir = File(temp, "splits")
            val useSplits = splitsDir.isDirectory
            val root = if (useSplits) splitsDir.absolutePath else temp.absolutePath
            val files = collectApks(root, archive = true)
            if (files.isEmpty()) throw IOException("Archive contains no .apk files under ${if (useSplits) "splits/" else "its root"}.")
            val relevant = entries.map { it.substringBefore('\t') }
                .filter { it.endsWith(".apk", ignoreCase = true) }
                .filter { name ->
                    name.split('/').none { it.startsWith('.') || it.lowercase(Locale.US) in ARCHIVE_SKIP_DIRS } &&
                        (!useSplits || name.startsWith("splits/"))
                }
            if (files.size != relevant.size) {
                throw IOException(
                    "Extraction incomplete: ${files.size} of ${relevant.size} APK(s) written. " +
                        "A native ZIP entry may exceed the 256 MB cap or use an unsupported method."
                )
            }
            return buildSet(path, files, temp.absolutePath)
        } catch (t: Throwable) {
            Native.deletePath(temp.absolutePath)
            throw t
        }
    }

    private fun collectApks(root: String, archive: Boolean): List<File> {
        val out = ArrayList<File>()
        fun walk(dir: String, depth: Int) {
            if (out.size > MAX_APKS) return
            val lines = Native.listDir(dir) ?: return
            for (line in lines) {
                val entry = Util.parseEntry(line)
                if (entry.name.startsWith('.')) continue
                if (entry.isDir) {
                    if (depth >= MAX_DEPTH) continue
                    if (archive && entry.name.lowercase(Locale.US) in ARCHIVE_SKIP_DIRS) continue
                    walk(Util.join(dir, entry.name), depth + 1)
                } else if (entry.name.endsWith(".apk", ignoreCase = true)) {
                    if (archive && entry.name.startsWith("._")) continue
                    out.add(File(Util.join(dir, entry.name)))
                    if (out.size > MAX_APKS) return
                }
            }
        }
        walk(root, 0)
        if (out.size > MAX_APKS) {
            throw IOException("More than $MAX_APKS APKs under $root. Point at one app's folder.")
        }
        return out.sortedBy { it.name.lowercase(Locale.US) }
    }

    private fun buildSet(source: String, files: List<File>, tempDir: String?): SplitSet {
        val all = files.map { file ->
            val info = runCatching { pm.getPackageArchiveInfo(file.absolutePath, 0) }.getOrNull()
            SplitApkCandidate(file, info)
        }
        val base = selectBase(all)
        val info = base.info
            ?: throw IOException("Base APK ${base.file.name} has no readable manifest; PackageManager rejected it.")
        val pkg = info.packageName
            ?: throw IOException("Base APK ${base.file.name} has no package name.")
        val code = versionCodeOf(info)
        val label = info.applicationInfo?.let { ai ->
            runCatching { pm.getApplicationLabel(ai).toString() }.getOrNull()
        }?.takeIf { it.isNotBlank() } ?: pkg

        val mixed = all.firstOrNull { it.packageName != null && it.packageName != pkg }
        if (mixed != null) {
            throw IOException("Mixed packages: $pkg (${base.file.name}) and ${mixed.packageName} (${mixed.file.name}).")
        }
        val mismatch = all.firstOrNull { it.info != null && it.versionCode > 0 && it.versionCode != code }
        if (mismatch != null) {
            throw IOException("Version mismatch: base $code vs ${mismatch.versionCode} (${mismatch.file.name}).")
        }

        val baseApk = SplitApk(base.file, true, pkg, null, label, base.file.length())
        val splits = all.filter { it !== base }.map {
            SplitApk(it.file, false, it.packageName, it.splitName, null, it.file.length())
        }
        val abis = LinkedHashSet<String>()
        val languages = LinkedHashSet<String>()
        val other = LinkedHashSet<String>()
        for (split in splits) {
            val token = tokenOf(split.splitName, split.name).replace('-', '_')
            when {
                token in ABI_TOKENS -> abis.add(token.replace("_v", "-v"))
                token in DPI_TOKENS -> other.add(token)
                LANG_TOKEN.matches(token) -> languages.add(token.replace('_', '-'))
                token.isNotBlank() -> other.add(split.splitName ?: token)
            }
        }
        return SplitSet(
            source = source,
            packageName = pkg,
            label = label,
            versionName = info.versionName,
            versionCode = code,
            minSdk = info.applicationInfo?.minSdkVersion ?: 0,
            targetSdk = info.applicationInfo?.targetSdkVersion ?: 0,
            base = baseApk,
            splits = splits,
            abis = abis.toList(),
            languages = languages.toList(),
            otherConfigs = other.toList(),
            unreadable = all.filter { it.info == null }.map { it.file.name },
            tempDir = tempDir
        )
    }

    private fun selectBase(all: List<SplitApkCandidate>): SplitApkCandidate {
        val strong = all.filter(::isStrongBase)
        if (strong.size == 1) return strong[0]
        if (strong.size > 1) {
            throw IOException("Multiple base APKs: ${strong.joinToString { it.file.name }}.")
        }
        val declared = all.filter { it.splitName.isNullOrBlank() }
        if (declared.size == 1) return declared[0]
        if (declared.size > 1) {
            val named = declared.filter { !looksLikeSplit(it.file.name) }
            if (named.size == 1) return named[0]
            throw IOException("Multiple base APKs: ${declared.joinToString { it.file.name }}. Point at one app's folder.")
        }
        val named = all.filter { !looksLikeSplit(it.file.name) }
        if (named.size == 1) return named[0]
        throw IOException(
            if (named.isEmpty()) "No base APK found: every file looks like a config split."
            else "Multiple possible base APKs: ${named.joinToString { it.file.name }}."
        )
    }

    /**
     * Streams [set] into one MODE_FULL_INSTALL session and commits it. The
     * callback runs on the IO thread and is throttled to ~7 updates/second.
     * Throws (after abandoning an uncommitted session) when anything fails.
     */
    suspend fun install(set: SplitSet, onProgress: (SplitProgress) -> Unit): Int {
        val apks = set.apks
        val total = apks.sumOf { it.file.length() }
        val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL).apply {
            setAppPackageName(set.packageName)
            if (total > 0) setSize(total)
        }
        sessionId = -1
        var committed = false
        var session: PackageInstaller.Session? = null
        try {
            return withContext(Dispatchers.IO) {
                val id = installer.createSession(params)
                sessionId = id
                val s = installer.openSession(id)
                session = s
                var copied = 0L
                apks.forEachIndexed { index, apk ->
                    var last = 0L
                    fun report(force: Boolean = false) {
                        val now = SystemClock.elapsedRealtime()
                        if (force || now - last >= 150L) {
                            last = now
                            onProgress(SplitProgress(index, apks.size, copied, total, apk.name))
                        }
                    }
                    report(force = true)
                    FileInputStream(apk.file).use { input ->
                        s.openWrite(stageName(index, apk.name), 0, apk.file.length()).use { output ->
                            val buffer = ByteArray(64 * 1024)
                            while (true) {
                                coroutineContext.ensureActive()
                                val n = input.read(buffer)
                                if (n < 0) break
                                if (n == 0) continue
                                output.write(buffer, 0, n)
                                copied += n
                                report()
                            }
                            output.flush()
                            s.fsync(output)
                        }
                    }
                    report(force = true)
                }
                val callback = Intent(resultAction).setPackage(app.packageName)
                val flags = PendingIntent.FLAG_UPDATE_CURRENT or
                    (if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0)
                val pending = PendingIntent.getBroadcast(app, id, callback, flags)
                s.commit(pending.intentSender)
                committed = true
                id
            }
        } catch (t: Throwable) {
            if (!committed) {
                runCatching { session?.abandon() }
                abandon(sessionId)
            }
            throw t
        } finally {
            runCatching { session?.close() }
        }
    }

    private companion object {
        const val MAX_APKS = 200
        const val MAX_DEPTH = 3
        val ARCHIVE_SKIP_DIRS = setOf("standalones", "instant", "__MACOSX")
        val ABI_TOKENS = setOf(
            "arm64_v8a", "armeabi_v7a", "armeabi", "x86_64", "x86", "mips", "mips64", "riscv64"
        )
        val DPI_TOKENS = setOf("ldpi", "mdpi", "hdpi", "xhdpi", "xxhdpi", "xxxhdpi", "tvdpi", "nodpi", "anydpi")
        val LANG_TOKEN = Regex("^[a-z]{2,3}([_-][a-z0-9]{2,4})*$")
    }
}

private class SplitApkCandidate(val file: File, val info: PackageInfo?) {
    val packageName: String? get() = info?.packageName
    val splitName: String?
        get() = info?.splitNames?.firstOrNull { it.isNotBlank() }
            ?: info?.applicationInfo?.splitNames?.firstOrNull { it.isNotBlank() }
    val versionCode: Long get() = info?.let { versionCodeOf(it) } ?: -1L
}

private fun versionCodeOf(info: PackageInfo): Long {
    @Suppress("DEPRECATION")
    return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) info.longVersionCode else info.versionCode.toLong()
}

private fun isStrongBase(c: SplitApkCandidate): Boolean {
    val name = c.file.name.lowercase(Locale.US)
    val pkg = c.packageName?.lowercase(Locale.US)
    return name == "base.apk" || name == "base-master.apk" || (pkg != null && name == "$pkg.apk")
}

private fun looksLikeSplit(name: String): Boolean {
    val n = name.lowercase(Locale.US)
    if (n == "base.apk" || n == "base-master.apk") return false
    return n.startsWith("config.") || n.startsWith("config_") || n.startsWith("split_config") ||
        n.startsWith("split_") || n.startsWith("base-") || n.startsWith("base_") || n.contains(".config.")
}

private fun tokenOf(split: String?, fileName: String): String {
    val stem = if (fileName.endsWith(".apk", ignoreCase = true)) fileName.dropLast(4) else fileName
    val raw = (split?.takeIf { it.isNotBlank() } ?: stem).lowercase(Locale.US)
    return raw.substringAfterLast('.', raw).substringAfterLast('-')
}

private fun unsafeEntry(name: String): Boolean =
    name.startsWith("/") || name.split('/').any { it == ".." }

private fun stageName(index: Int, name: String): String {
    val clean = name.replace(Regex("[^A-Za-z0-9._-]"), "_")
    val suffix = if (clean.endsWith(".apk", ignoreCase = true)) clean.takeLast(4) else ".apk"
    return "$index-" + clean.dropLast(suffix.length).take(60) + suffix
}
