package org.agentej.android.ui

import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color

/*
 * Neutral-grey chrome, measured against MT Manager (docs/mt-ui-analysis.md).
 * Blue is the only chrome accent and means "actionable" (links, selection,
 * focus); green is reserved for success, amber/red for warnings/errors.
 * Both themes expose the same semantic slots — screens never hardcode a colour.
 */
private val EjDarkScheme = darkColorScheme(
    primary = Color(0xFF6AA6FF),
    onPrimary = Color(0xFF07162E),
    primaryContainer = Color(0xFF1D3557),
    onPrimaryContainer = Color(0xFFD6E4FF),
    secondary = Color(0xFF9AA1AB),
    onSecondary = Color(0xFF111418),
    tertiary = Color(0xFF3DDC84),
    onTertiary = Color(0xFF04120A),
    background = Color(0xFF16191E),
    onBackground = Color(0xFFEDF0F4),
    surface = Color(0xFF111418),
    onSurface = Color(0xFFEDF0F4),
    surfaceVariant = Color(0xFF1F242B),
    onSurfaceVariant = Color(0xFFA7AFBA),
    surfaceContainerLowest = Color(0xFF0C0E11),
    surfaceContainerLow = Color(0xFF1A1E24),
    surfaceContainer = Color(0xFF1F242B),
    surfaceContainerHigh = Color(0xFF262C34),
    surfaceContainerHighest = Color(0xFF303740),
    inverseSurface = Color(0xFFEDF0F4),
    inverseOnSurface = Color(0xFF16191E),
    outline = Color(0xFF3F4650),
    outlineVariant = Color(0xFF2A3038),
    error = Color(0xFFFF8A8A),
    onError = Color(0xFF3A0A0A),
    scrim = Color(0xFF000000)
)

private val EjLightScheme = lightColorScheme(
    primary = Color(0xFF2F6FE0),
    onPrimary = Color(0xFFFFFFFF),
    primaryContainer = Color(0xFFDCE8FF),
    onPrimaryContainer = Color(0xFF0B2A5E),
    secondary = Color(0xFF5C6673),
    onSecondary = Color(0xFFFFFFFF),
    tertiary = Color(0xFF1F9254),
    onTertiary = Color(0xFFFFFFFF),
    background = Color(0xFFF4F6F9),
    onBackground = Color(0xFF15191E),
    surface = Color(0xFFFFFFFF),
    onSurface = Color(0xFF15191E),
    surfaceVariant = Color(0xFFE8ECF2),
    onSurfaceVariant = Color(0xFF586270),
    surfaceContainerLowest = Color(0xFFFFFFFF),
    surfaceContainerLow = Color(0xFFF8FAFC),
    surfaceContainer = Color(0xFFEFF2F6),
    surfaceContainerHigh = Color(0xFFE7EBF1),
    surfaceContainerHighest = Color(0xFFDDE3EA),
    inverseSurface = Color(0xFF1B1F24),
    inverseOnSurface = Color(0xFFF4F6F9),
    outline = Color(0xFFC0C8D3),
    outlineVariant = Color(0xFFE1E6ED),
    error = Color(0xFFD93025),
    onError = Color(0xFFFFFFFF),
    scrim = Color(0xFF000000)
)

/** Roles Material has no slot for: file-type tiles, syntax, state. */
@Immutable
data class EjPalette(
    val tileDir: Color = Color(0xFF4A4F57),
    val tileApk: Color = Color(0xFF2F7D4F),
    val tileDex: Color = Color(0xFF357476),
    val tileArsc: Color = Color(0xFF985E00),
    val tileXml: Color = Color(0xFF314D9D),
    val tileZip: Color = Color(0xFF6B5410),
    val tileImg: Color = Color(0xFF3E6B3E),
    val tileSo: Color = Color(0xFF5A3E6B),
    val tileOther: Color = Color(0xFF3A3F46),
    val tileGlyph: Color = Color(0xFFF2F4F7),
    val tileFolder: Color = Color(0xFFD7DBE0),
    val success: Color = Color(0xFF3DDC84),
    val warning: Color = Color(0xFFE5B454),
    val selection: Color = Color(0x2E5B9BFF),
    /** Background of the dual-pane window that isn't focused: a step darker than background. */
    val paneIdle: Color = Color(0xFF111418),
    val match: Color = Color(0x40E5B454),
    val matchActive: Color = Color(0xE0B07A1C),
    val gutter: Color = Color(0xFF7E858F),
    // syntax
    val synKeyword: Color = Color(0xFFC792EA),
    val synDirective: Color = Color(0xFF82AAFF),
    val synString: Color = Color(0xFFC3E88D),
    val synNumber: Color = Color(0xFFF78C6C),
    val synComment: Color = Color(0xFF808892),
    val synType: Color = Color(0xFFFFCB6B),
    val synRegister: Color = Color(0xFF89DDFF),
    val synTag: Color = Color(0xFF7FB0FF),
    val synAttr: Color = Color(0xFFE5B454)
)

private val EjDarkPalette = EjPalette()

private val EjLightPalette = EjPalette(
    tileDir = Color(0xFF7A828D),
    tileApk = Color(0xFF2E8B57),
    tileDex = Color(0xFF2D7F81),
    tileArsc = Color(0xFFA96A00),
    tileXml = Color(0xFF3558B0),
    tileZip = Color(0xFF7C6214),
    tileImg = Color(0xFF3F7A3F),
    tileSo = Color(0xFF644878),
    tileOther = Color(0xFF5A626D),
    tileGlyph = Color(0xFFFFFFFF),
    tileFolder = Color(0xFFE4E8EE),
    success = Color(0xFF1F9254),
    warning = Color(0xFFB77400),
    selection = Color(0x242F6FE0),
    paneIdle = Color(0xFFEEF1F5),
    match = Color(0x66FFD54F),
    matchActive = Color(0xFFF2C14E),
    gutter = Color(0xFF8A929D),
    // syntax (light palette with readable contrast on white)
    synKeyword = Color(0xFF8E24AA),
    synDirective = Color(0xFF1565C0),
    synString = Color(0xFF2E7D32),
    synNumber = Color(0xFFD84315),
    synComment = Color(0xFF7A828C),
    synType = Color(0xFFA85E00),
    synRegister = Color(0xFF00697C),
    synTag = Color(0xFF1E62D0),
    synAttr = Color(0xFFA85E00)
)

val LocalEj = staticCompositionLocalOf { EjDarkPalette }

object Ej {
    val colors: EjPalette
        @Composable get() = LocalEj.current
}

@Composable
fun AgentXTheme(dark: Boolean = true, content: @Composable () -> Unit) {
    val scheme = if (dark) EjDarkScheme else EjLightScheme
    val palette = if (dark) EjDarkPalette else EjLightPalette
    CompositionLocalProvider(
        LocalEj provides palette,
        // Root content colour: Text() without an explicit color used to fall back
        // to black (LocalContentColor default), which vanished on the dark theme.
        LocalContentColor provides scheme.onBackground
    ) {
        MaterialTheme(colorScheme = scheme, typography = Typography(), content = content)
    }
}
