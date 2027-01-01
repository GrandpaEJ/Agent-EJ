package org.agentej.android

import android.content.res.AssetManager

/**
 * Thin Kotlin shell over the C core. Every filesystem, archive, AXML, ARSC,
 * DEX, Smali and signing operation happens in `libejcore.so`; Kotlin only
 * renders and routes taps.
 *
 * Calls that report an outcome return "rc<TAB>detail".
 */
object Native {
    init {
        System.loadLibrary("ejcore")
    }

    external fun init(assets: AssetManager, dataDir: String)
    external fun version(): String
    external fun homePath(): String
    external fun storageOk(): Boolean

    // filesystem
    external fun listDir(path: String): Array<String>?
    external fun statPath(path: String): String
    external fun diskStats(path: String): String
    external fun readText(path: String, max: Int): String?
    external fun writeText(path: String, text: String): Int
    external fun mkdirs(path: String): Int
    external fun deletePath(path: String): Int
    external fun renamePath(from: String, to: String): Int
    /** 0 ok, -1 io error, -2 target inside source, -3 target exists. Streams; folders recurse. */
    external fun copyPath(from: String, to: String): Int
    /** rename(2), falling back to copy + delete across filesystems. Same codes as copyPath. */
    external fun movePath(from: String, to: String): Int
    /** Case-insensitive name search under root; lines are "rel/path\tisDir\tsize\tmtime". */
    external fun findFiles(root: String, query: String, limit: Int): Array<String>?

    // archives
    external fun zipEntries(archive: String): Array<String>?
    external fun readEntry(archive: String, name: String): ByteArray?
    external fun extractAll(archive: String, outDir: String): Int
    external fun extractEntry(archive: String, name: String, outPath: String): Int
    external fun packDir(dir: String, output: String, sign: Boolean): Int
    external fun zipalign(input: String, output: String, align: Int): Int

    // binary resources
    external fun axmlDecode(archive: String, entry: String): String
    external fun axmlEncode(xml: String, output: String): String
    /** Translation mode: qualifiers of the <string> type, one per line ([entry] "" = a bare .arsc). */
    external fun arscLocales(archive: String, entry: String, type: String): String
    /** "id\tkey\tdefault\t[=text in qual]" per string, escaped. */
    external fun arscStringsIn(archive: String, entry: String, type: String, qual: String): String
    /** Writes texts for ids in qual: signed APK copy, or the table, at [output]. */
    external fun arscTranslate(archive: String, entry: String, qual: String, ids: IntArray, texts: Array<String>, output: String): String
    /** Encodes edited XML back into [entry] of [archive] (signed copy at [output]), or to [output] when entry is "". */
    external fun axmlSave(archive: String, entry: String, xml: String, output: String): String
    external fun arscStrings(archive: String, limit: Int): Array<String>?
    external fun arscPatch(archive: String, index: Int, value: String): String
    external fun arscDumpToml(archive: String, output: String): String
    external fun repairFile(input: String, output: String): String
    external fun axmlRepair(input: String, output: String): String

    // dex / smali
    external fun dexClasses(archive: String, entry: String): Array<String>?
    external fun dexSmali(archive: String, entry: String, index: Int): String
    external fun dexDump(archive: String, entry: String): String
    external fun smaliAssemble(srcDir: String, outDex: String): String
    external fun dexRepair(input: String, output: String): String
    /** Whole DEX (plain file, or [entry] inside [archive]) -> one .smali per class under [outDir]. */
    /** Dex editor session: parse once, then render classes by index. 0 = failed. */
    external fun dexOpen(archive: String, entry: String): Long
    external fun dexClassSmali(handle: Long, index: Int): String
    external fun dexClose(handle: Long)
    /** Dex editor save: rebuild the dexes holding edited classes; returns "rc\tdetail". */
    /** String pool of one dex, in pool order; null when it does not parse. */
    external fun dexStrings(archive: String, entry: String): Array<String>?
    /** Dex editor hammer. Per change: dex entry, class index (>=0 replace, or delete when smali is "";
     *  -1 new class; -2 just rebuild that dex) and smali. renFrom/renTo: descriptor renames, in order. */
    external fun dexSave(
        archive: String, entries: Array<String>, classIdx: IntArray, smali: Array<String>,
        renFrom: Array<String>, renTo: Array<String>, out: String
    ): String
    /** smali_rename over one class text ("La/B;" class or "La/b/" package descriptors). */
    external fun smaliRename(text: String, from: Array<String>, to: Array<String>): String
    /** Search one dex: rows "classIdx\tline\ttext"; null on an invalid query. kind/flags as dex_find.h. */
    external fun dexFind(archive: String, entry: String, kind: Int, query: String, flags: Int, scope: String, limit: Int): Array<String>?
    external fun dexToSmaliDir(archive: String, entry: String?, outDir: String): String
    /** One DEX file -> a JAR of JVM class files (native classfile writer). */
    external fun dexToJar(input: String, output: String): String
    /** A JAR (or one .class file) -> a DEX assembled by the native smali assembler. */
    external fun jarToDex(input: String, output: String): String
    /** One DEX file -> a Java source tree under outputDir (native decompiler). */
    external fun decompileJava(input: String, outputDir: String): String
    external fun readBytes(path: String, offset: Long, max: Int): ByteArray?

    // apk
    external fun apkAnalyze(path: String): String
    external fun apkInfo(path: String): Array<String>?
    /** apk_sig_schemes bits: 1 V1, 2 V2, 4 V3, 8 V3.1, 16 source stamp; -1 unreadable. */
    external fun apkSigSchemes(path: String): Int
    external fun signApk(input: String, output: String): String
    external fun apkDecode(apk: String, outDir: String): String
    external fun apkBuild(srcDir: String, outApk: String): String
    external fun apkMerge(input: String, outApk: String): String
    external fun apkRepair(input: String, outApk: String): String
    external fun deobfRename(decodedDir: String): String
    external fun sigKill(input: String, outApk: String): String

    // metrics / diagnostics
    /** One-line process JSON (pid, threads, rss, vm, cpu, wall), or "-1\tdetail". */
    external fun metricsRead(): String

    // system monitor
    /** Device-wide memory/load and cumulative CPU times; poll and diff total_ms/busy_ms for instantaneous %. */
    external fun sysinfoRead(): String

    // elf
    /** Human report for a plain ELF, or [entry] inside [path]; "" when it does not parse. */
    external fun elfReport(path: String, entry: String?): String
    /** Rows "idx\tname\ttype\taddr\toffset\tsize\tflags"; addr/offset/size/flags in hex. */
    external fun elfSections(path: String, entry: String?): Array<String>?
    /** Rows "bind\ttype\tvalue\tsize\tname" (dynsym then symtab), limited by [limit]. */
    external fun elfSymbols(path: String, entry: String?, limit: Int): Array<String>?
    /** DT_NEEDED library names (capped at 4096); use elfReport for the soname. */
    external fun elfNeeded(path: String, entry: String?): Array<String>?

    // analysis
    /** One-line JSON verdict (v1/v2/v3/v3.1, zip, cert, sdk range); "-1\tdetail" when unreadable. */
    external fun verifyApk(path: String): String
    /** DEX counters as JSON (plain .dex, or [entry] inside an APK); "-1\tdetail" on a bad image. */
    external fun dexStats(path: String, entry: String?): String
    /** mode: "callers" | "find" | "callees"; query: method sig / substring / class descriptor. */
    external fun dexRefs(path: String, entry: String?, mode: String, query: String, limit: Int): String
    /** Semantic JSON diff of two DEX images; "-1\tdetail" when either image is unreadable. */
    external fun dexDiff(pathA: String, entryA: String?, pathB: String, entryB: String?): String

    // process manager
    /** /proc list as JSON {status,count,total,sort,limit,filter,truncated,processes[...]}; [limit] max 512. */
    external fun procList(sort: String, limit: Int, filter: String): String
    /** One JSON object ({status,pid,ppid,uid,state,...}) or "-1\tdetail" when the pid is gone. */
    external fun procInfo(pid: Int): String
    /** Sends [signal] (clamped 0..64) to [pid] via procman_kill; [force] allows pid 1. "0" or "-1\tdetail". */
    external fun procKill(pid: Int, signal: Int, force: Boolean): String

    // terminal
    /** PTY running [command], or an interactive shell when null; cols 20..300, rows 5..200; 0 on failure. */
    external fun termOpen(command: String?, cols: Int, rows: Int): Long
    /** Same as [termOpen] but runs [shell] instead of /system/bin/sh. A null [shell] keeps the
     *  default; an empty shell is rejected (0). There is no bundled root logic: `/system/bin/su`
     *  may prompt on-device, and a missing/denied su ends in EOF right after open. */
    external fun termOpenShell(shell: String?, command: String?, cols: Int, rows: Int): Long
    /** Writes [data] as UTF-8; returns bytes accepted (may be partial) or -1. */
    external fun termWrite(handle: Long, data: String): Int
    /** Raw pending bytes (up to 4096); empty array = timeout, null = EOF/error. [timeoutMs] clamped 0..5000. */
    external fun termRead(handle: Long, timeoutMs: Int): ByteArray?
    /** Resizes the PTY (cols 20..300, rows 5..200); 0 ok, -1 invalid handle. */
    external fun termResize(handle: Long, cols: Int, rows: Int): Int
    /** Closes the PTY, kills and reaps the child; safe on 0. */
    external fun termClose(handle: Long)
    /** One-shot command as JSON {status,exit_code,output}; status 1 = engine failure, 124 = timeout.
     *  [timeoutMs] clamped 1..120000; captured output is capped near 4 MiB. */
    external fun termExec(command: String, timeoutMs: Int): String

    // archive (tar/gzip beyond the zip calls above)
    /** "zip", "tar", "gzip" or "unknown", detected by content rather than extension. */
    external fun archiveKind(path: String): String
    /** Rows "idx\tname\tsize\tdir" (dir 0/1, C0 controls in names become spaces);
     *  null when the archive cannot be opened. */
    external fun archiveList(path: String): Array<String>?
    /** Extracts all safe entries below [out]; "0\tdetail" or "-1\tdetail". */
    external fun archiveExtract(path: String, out: String): String
    /** Deterministic ustar of [dir] at [out]; [gzip] writes a .tar.gz. An existing
     *  output is replaced. "0\tdetail" or "-1\tdetail". */
    external fun archiveCreate(dir: String, out: String, gzip: Boolean): String
    /** One gzip member (mtime 0) at [out]; "0\tdetail" or "-1\tdetail". */
    external fun gzipCompress(path: String, out: String): String
    /** Concatenated gzip members; [maxOut] is clamped to 1..4 GiB, 0 = 1 GiB.
     *  "0\tdetail" or "-1\tdetail". */
    external fun gzipDecompress(path: String, out: String, maxOut: Long): String

    // file utilities
    /** [algos] is "md5,sha1,sha256,crc32" (also +, |, spaces; empty/all = every
     *  hash). Returns "md5=... sha1=..." or "-1\tdetail". */
    external fun hashFile(path: String, algos: String): String
    /** Core JSON {status,dir,dry_run,recursive,changes[...],scanned,matched,renamed,skipped,failed};
     *  status -1 + error when the root cannot be read. */
    external fun batchRename(
        dir: String, pattern: String, replacement: String, prefix: String, suffix: String,
        start: Int, dryRun: Boolean, recursive: Boolean
    ): String
    /** Numeric [mode] (masked with 07777, e.g. 493/0x1ED for 0755). JSON
     *  {status,path,mode,recursive,changed,failed,skipped}; status -1 + error on failure. */
    external fun chmodPath(path: String, mode: Int, recursive: Boolean): String
    /** uid/gid of -1 leave that id unchanged. JSON
     *  {status,path,uid,gid,recursive,changed,failed,skipped}; status -1 + error on failure. */
    external fun chownPath(path: String, uid: Int, gid: Int, recursive: Boolean): String
    /** Core JSON duplicate report; [maxFiles] <= 0 uses the core default (10000). */
    external fun findDuplicates(root: String, minSize: Long, maxFiles: Int): String
    /** Core JSON apparent-size report; [depth] 0..64, [limit] 1..1000 ([limit] <= 0 = 20). */
    external fun diskUsage(root: String, depth: Int, limit: Int): String
    /** Streams into "<outPrefix>.partNNN" (001...) without overwriting parts. JSON
     *  {status,path,out_prefix,chunk_size,parts,bytes}; status -1 + error on failure. */
    external fun splitFile(path: String, outPrefix: String, chunk: Long): String
    /** Joins parts 1..[parts] into [out] without overwriting it. JSON
     *  {status,prefix,out,parts,bytes}; status -1 + error on failure. */
    external fun joinFile(prefix: String, out: String, parts: Int): String

    // FTP server (LAN, RFC 959 subset, no TLS)
    /** Starts the blocking server in a detached thread and waits briefly for its
     *  listener. JSON {status,port,url[,note]}; status -1 + error on failure.
     *  [port] 0 binds an ephemeral port; [user] null/empty is anonymous. */
    external fun ftpStart(root: String, port: Int, user: String?, pass: String?, readOnly: Boolean): String
    /** Sets the stop flag and waits briefly for the worker; "0\tstopped",
     *  "0\tstopping" or "0\tnot running". */
    external fun ftpStop(): String
    /** JSON {status,running[,port,root,read_only,requests]}; running false when idle. */
    external fun ftpStatus(): String

    // FTP client
    /** Plaintext FTP only (no TLS/FTPS, no SFTP) and passive mode only; blocking, call on
     *  Dispatchers.IO. [port] outside 1..65535 falls back to 21; [user]/[pass] null mean
     *  anonymous. Returns a handle, or 0 when the host is unreachable, the port is closed or
     *  the login is rejected — this call carries no error detail. */
    external fun ftpConnect(host: String, port: Int, user: String?, pass: String?): Long
    /** Sends QUIT best-effort and frees the client; safe on 0. The handle is invalid afterwards. */
    external fun ftpClose(handle: Long)
    /** Current working directory, or "-1\tdetail". */
    external fun ftpPwd(handle: Long): String
    /** Changes directory; "0\tdetail" or "-1\tdetail". */
    external fun ftpCwd(handle: Long, dir: String): String
    /** Rows "type\tsize\tname" (type d/l/f, size -1 when unknown); [dir] null/empty lists the
     *  current directory. Throws IllegalStateException with the native detail when the server
     *  refuses; a 0 handle is rejected the same way. */
    external fun ftpList(handle: Long, dir: String?): Array<String>?
    /** Streams [remote] to [local] (temp file + rename); "0\tdetail" or "-1\tdetail". */
    external fun ftpDownload(handle: Long, remote: String, local: String): String
    /** Stores [local] at [remote] on the server; "0\tdetail" or "-1\tdetail". */
    external fun ftpUpload(handle: Long, local: String, remote: String): String
    /** DELE [remote]; "0\tdetail" or "-1\tdetail". */
    external fun ftpDelete(handle: Long, remote: String): String
    /** RNFR/RNTO; "0\tdetail" or "-1\tdetail". */
    external fun ftpRename(handle: Long, from: String, to: String): String
    /** MKD [dir]; "0\tdetail" or "-1\tdetail". */
    external fun ftpMkdir(handle: Long, dir: String): String

    // APK launcher icon
    /** Rows "entry\tconfig\tis_icon" (is_icon 0 = adaptive-icon XML, not replaceable);
     *  null when the APK or its manifest/resources cannot be read. */
    external fun apkIconList(path: String): Array<String>?
    /** Replaces every raster icon of the manifest icon resource, or just [entry] when
     *  non-empty. [key]/[cert] are optional signing paths (empty = unsigned / built-in
     *  certificate). "0\treplaced=N" or "-1\tdetail". */
    external fun apkIconReplace(apk: String, png: String, entry: String?, out: String, key: String?, cert: String?): String
}
