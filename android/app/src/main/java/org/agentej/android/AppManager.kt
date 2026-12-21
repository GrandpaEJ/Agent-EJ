package org.agentej.android

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.ActivityInfo
import android.content.pm.ApplicationInfo
import android.content.pm.PackageInfo
import android.content.pm.PackageManager
import android.content.pm.PermissionInfo
import android.content.pm.ProviderInfo
import android.content.pm.ServiceInfo
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.core.content.FileProvider
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.TimeUnit

/** A row in the installed-app list. Icons are loaded lazily by the UI. */
data class AppEntry(
    val packageName: String,
    val label: String,
    val versionName: String?,
    val versionCode: Long,
    val system: Boolean,
    val uid: Int,
    val size: Long,
    val installTime: Long,
    val updateTime: Long,
    val enabled: Boolean,
    /** Number of split APKs (0 when the app is a single APK). */
    val splits: Int = 0
)

data class PermissionRow(val name: String, val granted: Boolean, val runtime: Boolean)

data class ComponentRow(
    val name: String,
    val exported: Boolean,
    val enabled: Boolean,
    val permission: String?
)

/** Everything the detail screen shows; loaded on demand, never kept for the whole list. */
data class AppDetail(
    val packageName: String,
    val label: String,
    val versionName: String?,
    val versionCode: Long,
    val targetSdk: Int,
    val minSdk: Int,
    val uid: Int,
    val system: Boolean,
    val enabled: Boolean,
    val dataDir: String,
    val sourceDir: String,
    val splitDirs: List<String>,
    val installTime: Long,
    val updateTime: Long,
    val size: Long,
    val signatureSha256: String?,
    val signatureSubject: String?,
    val signerCount: Int,
    val permissions: List<PermissionRow>,
    val activities: List<ComponentRow>,
    val services: List<ComponentRow>,
    val receivers: List<ComponentRow>,
    val providers: List<ComponentRow>,
    val launchComponent: String?
)

data class RootStatus(val available: Boolean, val detail: String)
data class CommandResult(val ok: Boolean, val message: String)

enum class RootAction { FREEZE, UNFREEZE, CLEAR_DATA, FORCE_STOP }

private val PKG_RE = Regex("[A-Za-z0-9._]+")
private val COMPONENT_RE = Regex("[A-Za-z0-9._$/]+")

/** Installed packages with the one flag the list needs; sizes are the on-disk APK sizes. */
@Suppress("DEPRECATION")
fun loadInstalledApps(context: Context): List<AppEntry> {
    val pm = context.packageManager
    return pm.getInstalledPackages(PackageManager.GET_PERMISSIONS or 0).mapNotNull { pi ->
        val ai = pi.applicationInfo ?: return@mapNotNull null
        AppEntry(
            packageName = pi.packageName,
            label = labelOf(pm, ai, pi.packageName),
            versionName = pi.versionName,
            versionCode = if (Build.VERSION.SDK_INT >= 28) pi.longVersionCode else pi.versionCode.toLong(),
            system = systemApp(ai),
            uid = ai.uid,
            size = apkSize(ai),
            installTime = pi.firstInstallTime,
            updateTime = pi.lastUpdateTime,
            enabled = ai.enabled,
            splits = ai.splitSourceDirs?.size ?: 0
        )
    }
}

/** Detail data for one package; throws NameNotFoundException when it was uninstalled. */
@Suppress("DEPRECATION")
fun loadAppDetail(context: Context, packageName: String): AppDetail {
    val pm = context.packageManager
    val flags = PackageManager.GET_PERMISSIONS or PackageManager.GET_ACTIVITIES or
        PackageManager.GET_SERVICES or PackageManager.GET_RECEIVERS or PackageManager.GET_PROVIDERS or
        (if (Build.VERSION.SDK_INT >= 28) PackageManager.GET_SIGNING_CERTIFICATES else PackageManager.GET_SIGNATURES)
    val pi = pm.getPackageInfo(packageName, flags)
    val ai = pi.applicationInfo ?: error("No application info for $packageName")
    val signers = if (Build.VERSION.SDK_INT >= 28) pi.signingInfo?.apkContentsSigners else pi.signatures
    val cert = signers?.firstOrNull()?.toByteArray()
    val requested = pi.requestedPermissions.orEmpty()
    val requestFlags = pi.requestedPermissionsFlags
    val permissions = requested.mapIndexed { i, name ->
        val flag = requestFlags?.getOrNull(i)
        val granted = if (flag != null) flag and PackageInfo.REQUESTED_PERMISSION_GRANTED != 0
        else pm.checkPermission(name, packageName) == PackageManager.PERMISSION_GRANTED
        PermissionRow(name, granted, isRuntimePermission(pm, name))
    }
    return AppDetail(
        packageName = pi.packageName,
        label = labelOf(pm, ai, pi.packageName),
        versionName = pi.versionName,
        versionCode = if (Build.VERSION.SDK_INT >= 28) pi.longVersionCode else pi.versionCode.toLong(),
        targetSdk = ai.targetSdkVersion,
        minSdk = ai.minSdkVersion,
        uid = ai.uid,
        system = systemApp(ai),
        enabled = ai.enabled,
        dataDir = ai.dataDir ?: "—",
        sourceDir = ai.sourceDir ?: "—",
        splitDirs = ai.splitSourceDirs?.toList().orEmpty(),
        installTime = pi.firstInstallTime,
        updateTime = pi.lastUpdateTime,
        size = apkSize(ai),
        signatureSha256 = cert?.let(::sha256Fingerprint),
        signatureSubject = cert?.let(::certSubject),
        signerCount = signers?.size ?: 0,
        permissions = permissions,
        activities = activityRows(pi.activities),
        services = serviceRows(pi.services),
        receivers = activityRows(pi.receivers),
        providers = providerRows(pi.providers),
        launchComponent = pm.getLaunchIntentForPackage(packageName)?.component?.flattenToShortString()
    )
}

private fun labelOf(pm: PackageManager, ai: ApplicationInfo, fallback: String): String =
    runCatching { pm.getApplicationLabel(ai).toString() }.getOrDefault(fallback)

private fun systemApp(ai: ApplicationInfo): Boolean =
    ai.flags and (ApplicationInfo.FLAG_SYSTEM or ApplicationInfo.FLAG_UPDATED_SYSTEM_APP) != 0

fun apkSize(ai: ApplicationInfo): Long {
    var total = ai.sourceDir?.let { File(it).length() } ?: 0L
    ai.splitSourceDirs?.forEach { total += File(it).length() }
    return total
}

private fun activityRows(list: Array<ActivityInfo>?): List<ComponentRow> =
    list.orEmpty().mapNotNull { c ->
        val name = c.name ?: return@mapNotNull null
        ComponentRow(name, c.exported, c.enabled, c.permission)
    }

private fun serviceRows(list: Array<ServiceInfo>?): List<ComponentRow> =
    list.orEmpty().mapNotNull { c ->
        val name = c.name ?: return@mapNotNull null
        ComponentRow(name, c.exported, c.enabled, c.permission)
    }

private fun providerRows(list: Array<ProviderInfo>?): List<ComponentRow> =
    list.orEmpty().mapNotNull { c ->
        val name = c.name ?: return@mapNotNull null
        ComponentRow(name, c.exported, c.enabled, c.readPermission)
    }

@Suppress("DEPRECATION")
private fun isRuntimePermission(pm: PackageManager, name: String): Boolean = runCatching {
    val level = pm.getPermissionInfo(name, 0).protectionLevel and 0xf
    level == PermissionInfo.PROTECTION_DANGEROUS
}.getOrDefault(false)

private fun sha256Fingerprint(der: ByteArray): String =
    MessageDigest.getInstance("SHA-256").digest(der).joinToString("") { "%02X".format(it) }

private fun certSubject(der: ByteArray): String? = runCatching {
    (CertificateFactory.getInstance("X.509").generateCertificate(der.inputStream()) as X509Certificate)
        .subjectX500Principal.name
}.getOrNull()

private val SDK_NAMES = mapOf(
    21 to "5", 22 to "5.1", 23 to "6", 24 to "7", 25 to "7.1", 26 to "8", 27 to "8.1", 28 to "9", 29 to "10",
    30 to "11", 31 to "12", 32 to "12L", 33 to "13", 34 to "14", 35 to "15", 36 to "16", 37 to "17"
)

fun sdkLabel(api: Int): String = SDK_NAMES[api]?.let { "Android $it (API $api)" } ?: "API $api"

/** Where the APK backup goes by default; the backup dialog lets the user edit it. */
fun defaultBackupDir(packageName: String): String = Util.join(Workspace.output, "apps/$packageName")

/** Safe `<label>_<version>.apks` file name, with no path separators. */
fun apksBundleName(label: String, versionName: String?): String {
    fun part(raw: String): String = raw.map { ch ->
        if (ch.isLetterOrDigit() || ch == '.' || ch == '_' || ch == '-') ch else '_'
    }.joinToString("").take(40).trim('.', '_', ' ').ifBlank { "app" }
    return "${part(label)}_${part(versionName ?: "unknown")}.apks"
}

/** First free bundle path under [dir]. Stats the folder, so call on Dispatchers.IO. */
fun apksBackupPath(dir: String, label: String, versionName: String?): String =
    if (dir.isBlank()) "" else Outputs.free(Util.join(dir, apksBundleName(label, versionName)))

/** "su -c id" on a worker thread, with a short timeout so a pending prompt cannot hang the UI. */
fun detectRoot(): RootStatus = try {
    val p = ProcessBuilder("su", "-c", "id").redirectErrorStream(true).start()
    if (!p.waitFor(4, TimeUnit.SECONDS)) {
        p.destroyForcibly()
        RootStatus(false, "su did not answer (root prompt pending?)")
    } else {
        val out = p.inputStream.bufferedReader().use { it.readText() }.trim()
        if (p.exitValue() == 0 && out.contains("uid=0")) RootStatus(true, "su available")
        else RootStatus(false, out.lineSequence().firstOrNull().orEmpty().ifBlank { "su exited ${p.exitValue()}" })
    }
} catch (e: IOException) {
    RootStatus(false, "no su binary")
} catch (e: Exception) {
    RootStatus(false, e.message ?: "root check failed")
}

fun launchPackage(context: Context, packageName: String): String? = try {
    val intent = context.packageManager.getLaunchIntentForPackage(packageName)
        ?: return "No launchable activity"
    context.startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    null
} catch (e: Exception) {
    e.message ?: "Launch failed"
}

fun launchActivity(context: Context, packageName: String, className: String): String? = try {
    context.startActivity(
        Intent().setComponent(ComponentName(packageName, className)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    )
    null
} catch (e: Exception) {
    e.message ?: "Launch failed"
}

fun openAppInfo(context: Context, packageName: String): String? = try {
    context.startActivity(
        Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName"))
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    )
    null
} catch (e: Exception) {
    e.message ?: "Can't open app settings"
}

/** Shares the installed base APK; file_paths.xml maps both external storage and /. */
fun shareApk(context: Context, packageName: String): String? = try {
    @Suppress("DEPRECATION")
    val ai = context.packageManager.getPackageInfo(packageName, 0).applicationInfo
        ?: return "No application info"
    val path = ai.sourceDir ?: return "No APK path"
    val apk = File(path)
    val uri = FileProvider.getUriForFile(context, "${context.packageName}.files", apk)
    val send = Intent(Intent.ACTION_SEND).setType("application/vnd.android.package-archive")
        .putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
    context.startActivity(Intent.createChooser(send, "Share ${apk.name}").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    null
} catch (e: Exception) {
    e.message ?: "Share failed"
}

/** Blocks until the command finishes; the caller must be on Dispatchers.IO. */
private fun shell(command: String): CommandResult = try {
    val p = ProcessBuilder("su", "-c", command).redirectErrorStream(true).start()
    if (!p.waitFor(20, TimeUnit.SECONDS)) {
        p.destroyForcibly()
        CommandResult(false, "su timed out after 20 s")
    } else {
        val out = p.inputStream.bufferedReader().use { it.readText() }.trim()
        /* Only error-looking lines, not a package name that happens to contain "error". */
        val bad = out.lineSequence().map { it.trimStart() }.any { line ->
            line.startsWith("error", true) || line.startsWith("failure", true) ||
                line.startsWith("failed", true) || line.startsWith("exception", true) ||
                line.contains("Exception:", true)
        }
        CommandResult(p.exitValue() == 0 && !bad, out.ifBlank { if (p.exitValue() == 0) "done" else "exit ${p.exitValue()}" })
    }
} catch (e: Exception) {
    CommandResult(false, e.message ?: e.javaClass.simpleName)
}

private fun quote(s: String): String = "'" + s.replace("'", "'\\''") + "'"

fun rootAction(packageName: String, action: RootAction): CommandResult {
    if (!packageName.matches(PKG_RE)) return CommandResult(false, "Invalid package name")
    val command = when (action) {
        RootAction.FREEZE -> "pm disable-user --user 0 $packageName"
        RootAction.UNFREEZE -> "pm enable $packageName"
        RootAction.CLEAR_DATA -> "pm clear $packageName"
        RootAction.FORCE_STOP -> "am force-stop $packageName"
    }
    val r = shell(command)
    val confirmed = when (action) {
        RootAction.FREEZE -> r.message.contains("disabled", true)
        RootAction.UNFREEZE -> r.message.contains("enabled", true)
        RootAction.CLEAR_DATA -> r.message.contains("success", true)
        RootAction.FORCE_STOP -> true
    }
    return if (r.ok && confirmed) r else CommandResult(false, r.message)
}

fun setComponentEnabled(packageName: String, component: String, enabled: Boolean): CommandResult {
    if (!packageName.matches(PKG_RE) || !component.matches(COMPONENT_RE)) {
        return CommandResult(false, "Invalid component")
    }
    val target = quote("$packageName/$component")
    return shell("pm ${if (enabled) "enable" else "disable"} --user 0 $target")
}

/**
 * Copies the base APK and every split into [destination]. Direct copy first (installed
 * APKs are normally world-readable); with root, a failed direct copy is retried as su.
 */
@Suppress("DEPRECATION")
fun backupApks(context: Context, packageName: String, destination: String, rootAvailable: Boolean): CommandResult {
    if (destination.isBlank()) return CommandResult(false, "No destination folder")
    if (!destination.startsWith("/")) return CommandResult(false, "Use an absolute destination path")
    return try {
        val ai = context.packageManager.getPackageInfo(packageName, 0).applicationInfo
            ?: return CommandResult(false, "No application info")
        val root = File(destination)
        if (root.exists() && !root.isDirectory) return CommandResult(false, "$destination is not a folder")
        val stamp = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        val dir = if (root.isDirectory && !root.list().isNullOrEmpty()) File(root, "backup-$stamp") else root
        Native.mkdirs(dir.absolutePath)
        if (!dir.isDirectory && rootAvailable) shell("mkdir -p ${quote(dir.absolutePath)}")
        if (!dir.isDirectory) return CommandResult(false, "Can't create ${dir.absolutePath}")
        val sources = (listOfNotNull(ai.sourceDir) + ai.splitSourceDirs.orEmpty()).distinct()
        if (sources.isEmpty()) return CommandResult(false, "No APK paths")
        var copied = 0
        val failed = ArrayList<String>()
        for (source in sources) {
            val name = File(source).name
            val target = File(dir, name)
            var rc = if (File(source).canRead()) Native.copyPath(source, target.absolutePath) else -1
            if (rc != 0 && rootAvailable) {
                val cp = shell("cp -f ${quote(source)} ${quote(target.absolutePath)}")
                if (cp.ok && target.isFile) rc = 0
            }
            if (rc == 0) copied++ else failed += "$name (${if (rc == -1) "copy failed" else "rc $rc"})"
        }
        val where = dir.absolutePath
        when {
            copied == 0 -> CommandResult(false, "Nothing copied to $where: ${failed.joinToString("; ")}")
            failed.isEmpty() -> CommandResult(true, "$copied/${sources.size} APKs → $where")
            else -> CommandResult(false, "$copied/${sources.size} APKs → $where; failed: ${failed.joinToString("; ")}")
        }
    } catch (e: Exception) {
        CommandResult(false, e.message ?: "Backup failed")
    }
}

/**
 * Builds an EJ-compatible `.apks` ZIP with `splits/base.apk` and
 * `splits/<split>.apk` entries, then removes the temp tree.
 *
 * `Native.kt` in this revision exposes `packDir(dir, out, sign)` but not
 * `zipCreate(dir, out, compress, align)`. With `sign = false`, `packDir` is the
 * native ZIP-from-directory writer and produces the same bundle. If `zipCreate`
 * is added to Native.kt, it can replace the single `packDir` call with
 * `Native.zipCreate(temp.absolutePath, output, compress = true, align = 0)`.
 */
@Suppress("DEPRECATION")
fun backupAsApks(context: Context, packageName: String, output: String, rootAvailable: Boolean): CommandResult {
    if (output.isBlank()) return CommandResult(false, "No output file")
    if (!output.startsWith("/")) return CommandResult(false, "Use an absolute output path")
    if (!output.endsWith(".apks", true)) return CommandResult(false, "Output must end with .apks")
    val outFile = File(output)
    if (outFile.exists()) return CommandResult(false, "Output already exists: $output")
    return try {
        val ai = context.packageManager.getPackageInfo(packageName, 0).applicationInfo
            ?: return CommandResult(false, "No application info")
        val base = ai.sourceDir ?: return CommandResult(false, "No base APK path")
        val sources = (listOf(base) + ai.splitSourceDirs.orEmpty()).distinct()
        val missing = sources.filter { !File(it).isFile }
        if (missing.isNotEmpty()) {
            return CommandResult(false, "Missing APK(s): ${missing.joinToString { File(it).name }}")
        }
        val denied = sources.filter { !File(it).canRead() }
        if (denied.isNotEmpty() && !rootAvailable) {
            return CommandResult(false, "Unreadable APK(s), root needed: ${denied.joinToString { File(it).name }}")
        }
        val empty = sources.filter { File(it).canRead() && File(it).length() == 0L }
        if (empty.isNotEmpty()) {
            return CommandResult(false, "Empty APK file(s): ${empty.joinToString { File(it).name }}")
        }
        val temp = File(context.cacheDir, "apks-${packageName.take(80)}-${System.currentTimeMillis()}")
        val splitsDir = File(temp, "splits")
        try {
            Native.mkdirs(splitsDir.absolutePath)
            if (!splitsDir.isDirectory) return CommandResult(false, "Can't create the temp folder")
            for ((index, source) in sources.withIndex()) {
                val src = File(source)
                val name = if (index == 0) "base.apk" else src.name
                val dst = File(splitsDir, name)
                if (dst.exists()) return CommandResult(false, "Duplicate APK name: $name")
                val deniedSource = !src.canRead()
                var copied = false
                if (!deniedSource) {
                    copied = Native.copyPath(source, dst.absolutePath) == 0
                } else if (rootAvailable) {
                    /* Only a denied source uses su; the temp folder is app-writable. */
                    val cp = shell("cp -f ${quote(source)} ${quote(dst.absolutePath)}")
                    copied = cp.ok && dst.isFile
                }
                if (!copied) {
                    return CommandResult(false, "Copy failed: ${src.name}" + if (deniedSource) " (root copy)" else "")
                }
                val expected = src.length()
                if (!dst.isFile || dst.length() == 0L || (expected > 0 && dst.length() != expected)) {
                    return CommandResult(false, "Incomplete copy: ${src.name} (${dst.length()}/$expected bytes)")
                }
            }
            val parent = outFile.parentFile
            if (parent != null) {
                Native.mkdirs(parent.absolutePath)
                if (!parent.isDirectory) return CommandResult(false, "Can't create ${parent.absolutePath}")
            }
            val rc = Native.packDir(temp.absolutePath, output, false)
            if (rc != 0 || !outFile.isFile || outFile.length() == 0L) {
                if (outFile.isFile) Native.deletePath(output)
                return CommandResult(false, "Bundle creation failed (rc=$rc)")
            }
            CommandResult(true, "${sources.size} APKs, bundle → $output")
        } finally {
            Native.deletePath(temp.absolutePath)
        }
    } catch (e: Exception) {
        CommandResult(false, e.message ?: "Bundle failed")
    }
}

/** "My App_1.2.3" -> safe file stem with no path separators. */
private fun safeStem(label: String, versionName: String?): String {
    fun part(raw: String): String = raw.map { ch ->
        if (ch.isLetterOrDigit() || ch == '.' || ch == '_' || ch == '-') ch else '_'
    }.joinToString("").take(40).trim('.', '_', ' ').ifBlank { "app" }
    return "${part(label)}_${part(versionName ?: "unknown")}"
}

/** Copies one file directly, retrying through su when root is available. */
private fun copyApkFile(source: String, target: File, rootAvailable: Boolean): Boolean {
    if (File(source).canRead() && Native.copyPath(source, target.absolutePath) == 0) return true
    if (!rootAvailable) return false
    val cp = shell("cp -f ${quote(source)} ${quote(target.absolutePath)}")
    return cp.ok && target.isFile
}

/**
 * MT's Extract APK: single-APK apps become `<label>_<version>.apk` in [folder];
 * split apps become a `<label>_<version>/` folder with base.apk + split APKs.
 * Never overwrites: an existing name gets a " (n)" suffix.
 */
@Suppress("DEPRECATION")
fun extractApp(context: Context, packageName: String, folder: String, rootAvailable: Boolean): CommandResult {
    if (folder.isBlank()) return CommandResult(false, "No destination folder")
    if (!folder.startsWith("/")) return CommandResult(false, "Use an absolute destination path")
    return try {
        val pm = context.packageManager
        val pi = pm.getPackageInfo(packageName, 0)
        val ai = pi.applicationInfo ?: return CommandResult(false, "No application info")
        val base = ai.sourceDir ?: return CommandResult(false, "No base APK path")
        val splits = ai.splitSourceDirs.orEmpty().distinct().filter { it != base }
        val dest = File(folder)
        Native.mkdirs(folder)
        if (!dest.isDirectory && rootAvailable) shell("mkdir -p ${quote(folder)}")
        if (!dest.isDirectory) return CommandResult(false, "Can't create $folder")
        val stem = safeStem(labelOf(pm, ai, packageName), pi.versionName)
        if (splits.isEmpty()) {
            var target = File(dest, "$stem.apk")
            var n = 2
            while (target.exists() && n < 1000) target = File(dest, "$stem (${n++}).apk")
            if (!copyApkFile(base, target, rootAvailable)) {
                return CommandResult(false, "Can't read ${File(base).name}")
            }
            return CommandResult(true, "APK → ${target.absolutePath}")
        }
        var dir = File(dest, stem)
        var n = 2
        while (dir.exists() && !dir.list().isNullOrEmpty() && n < 1000) dir = File(dest, "$stem (${n++})")
        Native.mkdirs(dir.absolutePath)
        if (!dir.isDirectory) return CommandResult(false, "Can't create ${dir.absolutePath}")
        val sources = listOf(base) + splits.filter { File(it).isFile }
        var copied = 0
        val failed = ArrayList<String>()
        for ((index, source) in sources.withIndex()) {
            val name = if (index == 0) "base.apk" else File(source).name
            val target = File(dir, name)
            if (copyApkFile(source, target, rootAvailable)) copied++ else failed += name
        }
        when {
            copied == 0 -> CommandResult(false, "Nothing copied: ${failed.joinToString("; ")}")
            failed.isEmpty() -> CommandResult(true, "$copied APKs → ${dir.absolutePath}")
            else -> CommandResult(false, "$copied/${sources.size} APKs; failed: ${failed.joinToString("; ")}")
        }
    } catch (e: Exception) {
        CommandResult(false, e.message ?: "Extract failed")
    }
}
