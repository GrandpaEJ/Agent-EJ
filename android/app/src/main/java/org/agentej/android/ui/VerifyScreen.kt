package org.agentej.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.agentej.android.Native
import org.json.JSONObject

/**
 * `Native.verifyApk()` verdict: 1 pass, 0 fail/present-but-unverifiable,
 * -1 absent.  `v1` is the exception in the core: 0 also covers "absent",
 * while -1 means the META-INF signature files are malformed.
 */
private data class VerifyReport(
    val v1: Int, val v2: Int, val v3: Int, val v31: Int,
    val zipOk: Boolean, val certCount: Int,
    val certSha256: String, val certSubject: String,
    val minSdk: Int, val maxSdk: Int, val error: String
) {
    val passedBlocks: List<String>
        get() = buildList {
            if (v2 == 1) add("v2")
            if (v3 == 1) add("v3")
            if (v31 == 1) add("v3.1")
        }

    val verdict: Verdict
        get() = when {
            passedBlocks.isNotEmpty() && zipOk -> Verdict.VERIFIED
            v1 == 1 && zipOk -> Verdict.PARTIAL
            else -> Verdict.NOT_VERIFIED
        }
}

private enum class Verdict(val label: String) {
    VERIFIED("VERIFIED"),
    PARTIAL("PARTIAL"),
    NOT_VERIFIED("NOT VERIFIED")
}

/** Chip state, decoupled from the raw value because v1's 0 means "absent". */
private enum class SchemeStatus { PASS, FAIL, ABSENT }

private sealed interface VerifyState {
    data object Loading : VerifyState
    data class Ready(val report: VerifyReport) : VerifyState
    data class Failed(val detail: String) : VerifyState
}

/** Defensive: "-1<TAB>detail" and malformed JSON both become an error card. */
private fun parseVerifyResult(raw: String?): VerifyState {
    val text = raw?.trim().orEmpty()
    if (text.isEmpty()) return VerifyState.Failed("the native core returned no result")
    if (text == "-1" || text.startsWith("-1\t")) {
        val detail = text.substringAfter('\t', "").trim().replace('\n', ' ').replace('\r', ' ')
        return VerifyState.Failed(detail.ifBlank { "the native verifier could not read this APK" })
    }
    val json = runCatching { JSONObject(text) }.getOrNull()
        ?: return VerifyState.Failed("malformed verifier JSON: ${text.take(160)}")
    val rc = json.optInt("rc", -1)
    if (rc != 0) {
        val detail = json.text("detail").ifBlank { json.text("error") }
        return VerifyState.Failed(detail.ifBlank { "the native verifier returned rc=$rc" })
    }
    return VerifyState.Ready(
        VerifyReport(
            v1 = json.optInt("v1", -1),
            v2 = json.optInt("v2", -1),
            v3 = json.optInt("v3", -1),
            v31 = json.optInt("v31", -1),
            zipOk = json.optInt("zip_ok", 0) == 1,
            certCount = json.optInt("cert_count", 0).coerceAtLeast(0),
            certSha256 = json.text("cert_sha256"),
            certSubject = json.text("cert_subject"),
            minSdk = json.optInt("min_sdk", 0),
            maxSdk = json.optInt("max_sdk", 0),
            error = json.text("error")
        )
    )
}

/** org.json renders JSON null as the string "null"; never show that as a value. */
private fun JSONObject.text(key: String): String =
    optString(key, "").trim().takeUnless { it == "null" }.orEmpty()

/** Native v1/v2/v3/v3.1 + ZIP + certificate verdicts, read on the IO dispatcher. */
@Composable
fun VerifyScreen(apkPath: String, onBack: () -> Unit) {
    val fileName = apkPath.trimEnd('/').substringAfterLast('/').ifEmpty { apkPath }
    var state by remember(apkPath) { mutableStateOf<VerifyState>(VerifyState.Loading) }
    var reload by remember(apkPath) { mutableIntStateOf(0) }
    var loading by remember(apkPath) { mutableStateOf(true) }

    LaunchedEffect(apkPath, reload) {
        loading = true
        val raw = withContext(Dispatchers.IO) {
            runCatching { Native.verifyApk(apkPath) }.getOrElse { t ->
                "-1\t${t.javaClass.simpleName}: ${t.message ?: "call failed"}"
            }
        }
        state = parseVerifyResult(raw)
        loading = false
    }

    Column(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.surface).safeDrawingPadding()) {
        Surface(color = MaterialTheme.colorScheme.surface) {
            EjTopBar(
                title = fileName,
                subtitle = "APK signature verification",
                leading = { IconBtn(Icons.AutoMirrored.Filled.ArrowBack, "Back", onClick = onBack) }
            ) {
                IconBtn(Icons.Filled.Refresh, "Reload", enabled = !loading) { reload++ }
            }
        }
        if (loading) LinearProgressIndicator(Modifier.fillMaxWidth())
        else HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)

        when (val s = state) {
            is VerifyState.Loading -> Box(
                Modifier.weight(1f).fillMaxWidth(),
                contentAlignment = Alignment.Center
            ) { CircularProgressIndicator() }

            is VerifyState.Failed -> Column(Modifier.weight(1f).fillMaxWidth()) {
                EmptyState("Verification failed", s.detail, Modifier.weight(1f))
                TextButton(
                    onClick = { reload++ },
                    modifier = Modifier.align(Alignment.CenterHorizontally).padding(bottom = 24.dp)
                ) { Text("RETRY") }
            }

            is VerifyState.Ready -> ReportPane(s.report)
        }
    }
}

@Composable
private fun ReportPane(r: VerifyReport) {
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState())
            .padding(top = 8.dp, bottom = 24.dp)
    ) {
        VerdictBanner(r)
        VerifyCard("Signature schemes") {
            SchemeRow("v1 · JAR signature", v1Note(r.v1), v1Status(r.v1), digestOnly = true)
            SchemeRow("v2 · APK Signing Block", blockNote("v2", r.v2), blockStatus(r.v2))
            SchemeRow("v3 · key rotation", blockNote("v3", r.v3), blockStatus(r.v3))
            SchemeRow("v3.1 · SDK-targeted block", blockNote("v3.1", r.v31), blockStatus(r.v31))
            HorizontalDivider(
                modifier = Modifier.padding(horizontal = 16.dp),
                color = MaterialTheme.colorScheme.outlineVariant
            )
            SchemeRow(
                "ZIP integrity",
                if (r.zipOk) "CRC-32, sizes and local headers of every entry agree"
                else "one or more entries are corrupt or unreadable",
                if (r.zipOk) SchemeStatus.PASS else SchemeStatus.FAIL
            )
        }
        CertificateCard(r)
        if (r.minSdk != 0 || r.maxSdk != 0) SdkCard(r)
        if (r.error.isNotEmpty()) NoteCard(r.error)
        LimitsFootnote()
    }
}

@Composable
private fun VerdictBanner(r: VerifyReport) {
    val verdict = r.verdict
    val color = when (verdict) {
        Verdict.VERIFIED -> Ej.colors.success
        Verdict.PARTIAL -> Ej.colors.warning
        Verdict.NOT_VERIFIED -> MaterialTheme.colorScheme.error
    }
    val detail = when (verdict) {
        Verdict.VERIFIED -> "signature verified: ${r.passedBlocks.joinToString(" + ")} · ZIP integrity OK"
        Verdict.PARTIAL -> "v1 JAR digests are consistent · ZIP integrity OK · " +
            "the CMS signature is NOT cryptographically verified"
        Verdict.NOT_VERIFIED -> notVerifiedDetail(r)
    }
    Surface(
        color = color.copy(alpha = 0.12f),
        shape = RoundedCornerShape(10.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 5.dp)
    ) {
        Column(Modifier.padding(horizontal = 16.dp, vertical = 14.dp)) {
            Text(verdict.label, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = color)
            Text(
                detail, fontSize = 11.sp, lineHeight = 15.sp,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(top = 4.dp)
            )
        }
    }
}

private fun notVerifiedDetail(r: VerifyReport): String = when {
    !r.zipOk && (r.v2 == 0 || r.v3 == 0 || r.v31 == 0) ->
        "ZIP integrity failed · a signing block is present but was not verified"
    !r.zipOk -> "ZIP integrity failed"
    r.v2 == 0 || r.v3 == 0 || r.v31 == 0 ->
        "a signing block is present but was not verified (unsupported algorithm or bad signature)"
    else -> "no v2/v3/v3.1 signature passed and no consistent v1 digests"
}

private fun v1Note(v: Int) = when (v) {
    1 -> "JAR digests consistent; CMS signature not verified"
    0 -> "absent, or MANIFEST.MF digests do not match"
    else -> "malformed META-INF signature files"
}

/** The core documents v1 as 1 consistent, 0 absent (or inconsistent), -1 malformed. */
private fun v1Status(v: Int) = when (v) {
    1 -> SchemeStatus.PASS
    -1 -> SchemeStatus.FAIL
    else -> SchemeStatus.ABSENT
}

private fun blockNote(name: String, v: Int) = when (v) {
    1 -> "RSA PKCS#1 v1.5 signature and APK content digest verified"
    0 -> "present but not verified (unsupported algorithm or bad signature)"
    else -> "no $name signature"
}

private fun blockStatus(v: Int) = when (v) {
    1 -> SchemeStatus.PASS
    0 -> SchemeStatus.FAIL
    else -> SchemeStatus.ABSENT
}

@Composable
private fun SchemeRow(name: String, note: String, status: SchemeStatus, digestOnly: Boolean = false) {
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 7.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Column(Modifier.weight(1f).padding(end = 10.dp)) {
            Text(name, fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurface)
            Text(
                note, fontSize = 10.sp, lineHeight = 14.sp,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )
        }
        SchemeChip(status, digestOnly)
    }
}

@Composable
private fun SchemeChip(status: SchemeStatus, digestOnly: Boolean = false) {
    val color = when (status) {
        SchemeStatus.PASS -> if (digestOnly) Ej.colors.warning else Ej.colors.success
        SchemeStatus.FAIL -> MaterialTheme.colorScheme.error
        SchemeStatus.ABSENT -> MaterialTheme.colorScheme.onSurfaceVariant
    }
    val label = when (status) {
        SchemeStatus.PASS -> "pass"
        SchemeStatus.FAIL -> "fail"
        SchemeStatus.ABSENT -> "absent"
    }
    Surface(color = color.copy(alpha = 0.16f), shape = RoundedCornerShape(5.dp)) {
        Text(
            label, fontSize = 10.sp, fontWeight = FontWeight.Medium, color = color,
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
        )
    }
}

@Composable
private fun CertificateCard(r: VerifyReport) {
    val context = LocalContext.current
    VerifyCard("Signer certificate") {
        if (r.certSha256.isEmpty() && r.certSubject.isEmpty()) {
            Text(
                "No signer certificate was read. v2/v3/v3.1 certificates are only extracted " +
                    "from a signing block that verified.",
                fontSize = 11.sp, lineHeight = 15.sp,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)
            )
        } else {
            Text(
                "SHA-256", fontSize = 11.sp,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 10.dp)
            )
            Row(
                Modifier.fillMaxWidth().padding(start = 16.dp, end = 6.dp, top = 2.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                SelectionContainer(Modifier.weight(1f)) {
                    Text(
                        r.certSha256.ifEmpty { "—" },
                        fontSize = 11.sp, lineHeight = 16.sp,
                        fontFamily = FontFamily.Monospace,
                        color = MaterialTheme.colorScheme.onSurface
                    )
                }
                TextButton(
                    enabled = r.certSha256.isNotEmpty(),
                    onClick = { copyText(context, r.certSha256) }
                ) { Text("COPY", fontSize = 11.sp) }
            }
            FactRow("Subject", r.certSubject.ifEmpty { "—" }, mono = false)
            FactRow("Signer certs", if (r.certCount > 0) r.certCount.toString() else "unknown")
            Text(
                "Certificates in the first verified signer · 0 = unknown",
                fontSize = 10.sp,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 1.dp, bottom = 10.dp)
            )
        }
    }
}

@Composable
private fun SdkCard(r: VerifyReport) {
    VerifyCard("v3 signing range") {
        FactRow("Minimum SDK", if (r.minSdk != 0) r.minSdk.toString() else "—")
        FactRow("Maximum SDK", if (r.maxSdk != 0) r.maxSdk.toString() else "—")
        Text(
            "From the v3/v3.1 signed-data range · 0 = not reported",
            fontSize = 10.sp,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp)
        )
    }
}

@Composable
private fun NoteCard(message: String) {
    VerifyCard("First reported issue") {
        Text(
            message, fontSize = 11.sp, lineHeight = 15.sp, color = Ej.colors.warning,
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)
        )
    }
}

@Composable
private fun LimitsFootnote() {
    Text(
        "Verifier limits", fontSize = 11.sp, fontWeight = FontWeight.Medium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 16.dp, bottom = 4.dp)
    )
    Text(
        "• RSA PKCS#1 v1.5 with SHA-256/SHA-512 only.\n" +
            "• v1 checks JAR digest consistency only; the PKCS#7/CMS signature is " +
            "NOT cryptographically verified.\n" +
            "• Certificate chains/trust, revocation and validity dates are not checked.\n" +
            "• RSA-PSS, ECDSA and DSA signatures show as unverifiable, never as a pass.",
        fontSize = 10.sp, lineHeight = 15.sp,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(horizontal = 16.dp)
    )
}

/** Grouped MT-style info block, matching the diagnostics screen's cards. */
@Composable
private fun VerifyCard(title: String, content: @Composable ColumnScope.() -> Unit) {
    Surface(
        color = MaterialTheme.colorScheme.surfaceContainer,
        shape = RoundedCornerShape(8.dp),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 5.dp)
    ) {
        Column(Modifier.padding(bottom = 2.dp)) {
            Text(
                title, fontSize = 12.sp, fontWeight = FontWeight.Medium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 1.dp)
            )
            content()
        }
    }
}
