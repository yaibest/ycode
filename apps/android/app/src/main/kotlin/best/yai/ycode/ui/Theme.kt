// YCode's colors over Material 3's controls (2026-12-18, the person's choice): the desktop's two built-in looks
// (src/ui/look/theme.c, the dark and the light one) laid onto Material's color roles, Material You's wallpaper colors
// off. The state colors (running blue, waiting amber, error red, to review green) and the code's colors are the
// desktop's too (theme.c's syntax[] through its token table), so a file looks the same on the phone as in the window.
package best.yai.ycode.ui

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Shapes
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.ReadOnlyComposable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import best.yai.ycode.client.J

/** The colors YCode adds to Material's: the page's layers, the text's three strengths, the states', the code's. */
@Immutable
data class YColors(
    val dark: Boolean,
    val bg: Color, val card: Color, val raised: Color, val fill: Color, val fill2: Color, val line: Color,
    val ink: Color, val dim: Color, val faint: Color,
    val accent: Color, val onAccent: Color, val accentFill: Color, val selection: Color,
    val run: Color, val wait: Color, val err: Color, val rev: Color,
    val code: Color, val bubble: Color,
    /** theme.c's syntax[]: text, keyword, builtin, string, number, comment, function, decorator, property */
    val syntax: List<Color>,
)

private fun c(rgb: Long) = Color(0xFF000000 or rgb)

/** the desktop's dark look: frame 15171C, card 1B1E24, popup 23272E */
val Night = YColors(
    dark = true,
    bg = c(0x15171C), card = c(0x1B1E24), raised = c(0x23272E), fill = c(0x262A32), fill2 = c(0x2E333C), line = c(0x2C3038),
    ink = c(0xD4D8DF), dim = c(0x959CA8), faint = c(0x656C78),
    accent = c(0x78AEF2), onAccent = c(0x0B1A2E), accentFill = c(0x3D6FC4), selection = c(0x2C4468),
    run = c(0x72A7EC), wait = c(0xE2BA6A), err = c(0xF07F7F), rev = c(0x5FBFA0),
    code = c(0x111317), bubble = c(0x23272E),
    syntax = listOf(c(0xD4D8DF), c(0xD7915C), c(0x6DDAD6), c(0x75B18B), c(0xC28EC4), c(0x7F8796), c(0x6FB7F0), c(0xE4CF7A), c(0xF9AEB9)),
)

/** the desktop's light look: frame E9EBEF, card FBFBFC, popup FFFFFF */
val Day = YColors(
    dark = false,
    bg = c(0xF3F4F6), card = c(0xFFFFFF), raised = c(0xFFFFFF), fill = c(0xE9EBEF), fill2 = c(0xE0E3E8), line = c(0xDCDFE4),
    ink = c(0x24272E), dim = c(0x5C6370), faint = c(0x9AA0AB),
    accent = c(0x2B66D2), onAccent = c(0xFFFFFF), accentFill = c(0x2B66D2), selection = c(0xC9DCFA),
    run = c(0x2B66D2), wait = c(0x9A6200), err = c(0xC2373A), rev = c(0x16805F),
    code = c(0xEFF1F4), bubble = c(0xE9EBEF),
    syntax = listOf(c(0x24272E), c(0xA43E3A), c(0x156686), c(0x1D691A), c(0x58309D), c(0x6B717D), c(0x0A59CA), c(0x574504), c(0x7E2166)),
)

private fun scheme(y: YColors): ColorScheme = if (y.dark) darkColorScheme(
    primary = y.accent, onPrimary = y.onAccent, primaryContainer = y.accentFill, onPrimaryContainer = Color.White,
    secondary = y.dim, onSecondary = y.bg, secondaryContainer = y.selection, onSecondaryContainer = y.ink,
    tertiary = y.wait, onTertiary = y.bg,
    background = y.bg, onBackground = y.ink, surface = y.bg, onSurface = y.ink, surfaceVariant = y.raised, onSurfaceVariant = y.dim,
    surfaceTint = Color.Transparent,
    surfaceContainerLowest = c(0x111317), surfaceContainerLow = c(0x181A1F), surfaceContainer = y.card,
    surfaceContainerHigh = y.raised, surfaceContainerHighest = y.fill, surfaceBright = y.fill, surfaceDim = y.bg,
    outline = y.faint, outlineVariant = y.line, error = y.err, onError = y.bg, errorContainer = c(0x4A2323), onErrorContainer = y.err,
    inverseSurface = y.ink, inverseOnSurface = y.bg, inversePrimary = c(0x2B66D2), scrim = Color.Black,
) else lightColorScheme(
    primary = y.accent, onPrimary = y.onAccent, primaryContainer = y.selection, onPrimaryContainer = c(0x0A3A8A),
    secondary = y.dim, onSecondary = Color.White, secondaryContainer = y.selection, onSecondaryContainer = y.ink,
    tertiary = y.wait, onTertiary = Color.White,
    background = y.bg, onBackground = y.ink, surface = y.bg, onSurface = y.ink, surfaceVariant = y.fill, onSurfaceVariant = y.dim,
    surfaceTint = Color.Transparent,
    surfaceContainerLowest = Color.White, surfaceContainerLow = c(0xF6F7F8), surfaceContainer = y.card,
    surfaceContainerHigh = c(0xEEF0F2), surfaceContainerHighest = y.fill, surfaceBright = Color.White, surfaceDim = y.fill,
    outline = y.faint, outlineVariant = y.line, error = y.err, onError = Color.White, errorContainer = c(0xF8DADA), onErrorContainer = c(0x7A1F21),
    inverseSurface = c(0x2E3138), inverseOnSurface = c(0xF0F1F3), inversePrimary = c(0x78AEF2), scrim = Color.Black,
)

val LocalY = staticCompositionLocalOf { Night }

/** the colors of the look in use */
object Y {
    val c: YColors @Composable @ReadOnlyComposable get() = LocalY.current
    val mono = FontFamily.Monospace
    /** corners a step under Material's (the desktop's are small) */
    val radius = 8.dp
}

private val shapes = Shapes(
    extraSmall = RoundedCornerShape(4.dp), small = RoundedCornerShape(6.dp), medium = RoundedCornerShape(10.dp),
    large = RoundedCornerShape(14.dp), extraLarge = RoundedCornerShape(22.dp),
)

/** the theme: "system" follows the device, "dark" and "light" pick one (Settings › Appearance) */
@Composable
fun YTheme(choice: String, content: @Composable () -> Unit) {
    val dark = when (choice) { "dark" -> true; "light" -> false; else -> isSystemInDarkTheme() }
    val y = if (dark) Night else Day
    val base = Typography()
    CompositionLocalProvider(LocalY provides y) {
        MaterialTheme(colorScheme = scheme(y), shapes = shapes, typography = base, content = content)
    }
}

/** its unread mark may be changed: a turn ended, and no other state shows before it (the window's may_unread) */
fun canMarkUnread(t: J) = t["turns"].int > 0 && t["parent"].i64 == 0L && t["pending"].int == 0 && t["ask"].isNull && !t["archived"].bool &&
    t["status"].s !in listOf("running", "starting", "error") && t["bg_tasks"].int + t["bg_agents"].int == 0

/** a thread's state color: waiting, running, error, to review; null for idle */
@Composable
fun stateColor(t: J): Color? {
    val y = Y.c
    if (t["pending"].int > 0 || !t["ask"].isNull) return y.wait
    return when (t["status"].s) {
        "running", "starting" -> y.run
        "error" -> y.err
        else -> if (t["unseen"].bool) y.rev else null
    }
}

/** the color of one of src/syntax's token kinds (client/views.c TOK_NAMES), by the desktop's table (theme.c shared[]) */
fun tokenColor(y: YColors, kind: String): Color = when (kind) {
    "keyword", "tag", "strong" -> y.syntax[1]
    "builtin", "type", "emphasis" -> y.syntax[2]
    "string", "inserted" -> y.syntax[3]
    "number", "escape" -> y.syntax[4]
    "comment" -> y.syntax[5]
    "function", "link" -> y.syntax[6]
    "decorator", "heading" -> y.syntax[7]
    "property", "variable", "attribute" -> y.syntax[8]
    "deleted" -> y.err
    "warning" -> y.wait
    else -> y.syntax[0]
}

/** small monospace capitals (the site's labels) */
val TagStyle = TextStyle(fontFamily = FontFamily.Monospace, fontWeight = FontWeight.SemiBold, fontSize = 11.sp, letterSpacing = 0.8.sp)
