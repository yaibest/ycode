/* The built-in themes after Night and Day: the default colors of common IDEs and popular editor themes, each from its
 * own published palette (the sources and their licenses are in NOTICE). A theme names only its own tokens; the rest
 * is derived as for any theme (theme.c's kit_palette_build). Where a source has no color for one of our tokens (the
 * floating layers, the dim text, a filled accent white text sits on) it takes the nearest color of the same palette.
 * They are listed in the settings' theme menus under their own names. */
#include "syntax/syntax.h"
#include <ykit/theme.h>
#include <string.h>

typedef char yc__tok_count_matches[YB_TOK_COUNT == KIT_TOKEN_COLORS ? 1 : -1];

/* One theme as written below: 0xRRGGBB; in tok[] 0 means "the syntax color it shares". syntax[] is text, keyword,
 * builtin, string, number, comment, function, decorator, property (YC_SC_*); git[] modified, added, deleted,
 * conflict. */
typedef struct {
    const char *id, *name;
    bool dark;
    uint32_t frame, card, popup, text, muted, dim, accent, accent_fill, selection, gutter, gutter_cur, error, warning;
    uint32_t git[KIT_GIT_COUNT], syntax[KIT_SC_COUNT], tok[KIT_TOKEN_COLORS], ansi[16];
} spec;

#define TK(k, c) [YB_TOK_##k] = 0x##c

static const spec SPECS[] = {
    /* ---- the IDEs' own ---- */

    /* VS Code (github.com/microsoft/vscode, extensions/theme-defaults: dark_modern.json over dark_plus and dark_vs;
     * the colors it leaves out are the workbench's defaults; MIT) */
    { "vscode-dark-modern", "VS Code Dark Modern", true,
      .frame = 0x181818, .card = 0x1F1F1F, .popup = 0x222222,
      .text = 0xCCCCCC, .muted = 0x9D9D9D, .dim = 0x6E7681,
      .accent = 0x4DAAFC, .accent_fill = 0x0078D4, .selection = 0x264F78,
      .gutter = 0x6E7681, .gutter_cur = 0xCCCCCC, .error = 0xF85149, .warning = 0xCCA700,
      .git = { 0xE2C08D, 0x81B88B, 0xC74E39, 0xE4676B },
      .syntax = { 0xD4D4D4, 0x569CD6, 0x4EC9B0, 0xCE9178, 0xB5CEA8, 0x6A9955, 0xDCDCAA, 0xDCDCAA, 0x9CDCFE },
      .tok = { TK(ESCAPE, D7BA7D), TK(VARIABLE, 9CDCFE), TK(TAG, 569CD6), TK(ATTRIBUTE, 9CDCFE), TK(HEADING, 569CD6),
               TK(LINK, 4DAAFC), TK(INSERTED, B5CEA8) },
      .ansi = { 0x000000, 0xCD3131, 0x0DBC79, 0xE5E510, 0x2472C8, 0xBC3FBC, 0x11A8CD, 0xE5E5E5,
                0x666666, 0xF14C4C, 0x23D18B, 0xF5F543, 0x3B8EEA, 0xD670D6, 0x29B8DB, 0xE5E5E5 } },
    { "vscode-light-modern", "VS Code Light Modern", false,
      .frame = 0xF8F8F8, .card = 0xFFFFFF, .popup = 0xF8F8F8,
      .text = 0x3B3B3B, .muted = 0x616161, .dim = 0x9A9A9A,
      .accent = 0x005FB8, .accent_fill = 0x005FB8, .selection = 0xADD6FF,
      .gutter = 0x6E7681, .gutter_cur = 0x171184, .error = 0xE51400, .warning = 0xBF8803,
      .git = { 0x895503, 0x587C0C, 0xAD0707, 0xAD0707 },
      .syntax = { 0x3B3B3B, 0x0000FF, 0x267F99, 0xA31515, 0x098658, 0x008000, 0x795E26, 0x795E26, 0x001080 },
      .tok = { TK(ESCAPE, EE0000), TK(VARIABLE, 001080), TK(TAG, 800000), TK(ATTRIBUTE, E50000), TK(HEADING, 800000),
               TK(LINK, 005FB8), TK(INSERTED, 098658) },
      .ansi = { 0x000000, 0xCD3131, 0x107C10, 0x949800, 0x0451A5, 0xBC05BC, 0x0598BC, 0x555555,
                0x666666, 0xF14C4C, 0x14CE14, 0xB5BA00, 0x3B8EEA, 0xD670D6, 0x29B8DB, 0xA5A5A5 } },

    /* JetBrains (github.com/JetBrains/intellij-community, platform-resources: the Darcula, IntelliJ Light and New UI
     * "Dark" editor schemes and their UI themes; Apache-2.0). Their schemes give errors only as underlines: the error
     * colors here are the UI's error labels. */
    { "darcula", "Darcula", true,
      .frame = 0x3C3F41, .card = 0x2B2B2B, .popup = 0x46484A,
      .text = 0xA9B7C6, .muted = 0x808080, .dim = 0x606366,
      .accent = 0x589DF6, .accent_fill = 0x365880, .selection = 0x214283,
      .gutter = 0x606366, .gutter_cur = 0xA4A3A3, .error = 0xFF6B68, .warning = 0xBE9117,
      .git = { 0x6897BB, 0x629755, 0x6C6C6C, 0xD5756C },
      .syntax = { 0xA9B7C6, 0xCC7832, 0xCC7832, 0x6A8759, 0x6897BB, 0x808080, 0xFFC66D, 0xBBB529, 0x9876AA },
      .tok = { TK(TYPE, 769AA5), TK(ESCAPE, CC7832), TK(VARIABLE, A9B7C6), TK(TAG, E8BF6A), TK(ATTRIBUTE, BABABA),
               TK(HEADING, CC7832), TK(LINK, 287BDE), TK(INSERTED, 629755) },
      .ansi = { 0x000000, 0xF0524F, 0x5C962C, 0xA68A0D, 0x3993D4, 0xA771BF, 0x00A3A3, 0x808080,
                0x595959, 0xFF4050, 0x4FC414, 0xE5BF00, 0x1FB0FF, 0xED7EED, 0x00E5E5, 0xFFFFFF } },
    { "intellij-light", "IntelliJ Light", false,
      .frame = 0xF2F2F2, .card = 0xFFFFFF, .popup = 0xF7F7F7,
      .text = 0x080808, .muted = 0x6C707E, .dim = 0x8C8C8C,
      .accent = 0x006DCC, .accent_fill = 0x4989CC, .selection = 0xA6D2FF,
      .gutter = 0xADADAD, .gutter_cur = 0x767676, .error = 0xC7222D, .warning = 0x9E880D,
      .git = { 0x0032A0, 0x0A7700, 0x616161, 0xFF0000 },
      .syntax = { 0x080808, 0x0033B3, 0x0033B3, 0x067D17, 0x1750EB, 0x8C8C8C, 0x00627A, 0x9E880D, 0x871094 },
      .tok = { TK(TYPE, 000000), TK(ESCAPE, 0037A6), TK(VARIABLE, 080808), TK(TAG, 0033B3), TK(ATTRIBUTE, 174AD4),
               TK(HEADING, 0033B3), TK(LINK, 006DCC), TK(INSERTED, 067D17) },
      .ansi = { 0x000000, 0xCE0505, 0x067D17, 0xB28C00, 0x063FDB, 0xB309B3, 0x028E8E, 0x929292,
                0x656565, 0xFF1616, 0x16B42C, 0xECC32C, 0x2D61F0, 0xE617E6, 0x15C1C1, 0xC9C9C9 } },
    { "jetbrains-dark", "JetBrains Dark", true,
      .frame = 0x2B2D30, .card = 0x1E1F22, .popup = 0x2B2D30,
      .text = 0xDFE1E5, .muted = 0x9DA0A8, .dim = 0x6F737A,
      .accent = 0x548AF7, .accent_fill = 0x3574F0, .selection = 0x214283,
      .gutter = 0x4B5059, .gutter_cur = 0xA1A3AB, .error = 0xDB5C5C, .warning = 0xF2C55C,
      .git = { 0x70AEFF, 0x73BD79, 0x6F737A, 0xDE6A66 },
      .syntax = { 0xBCBEC4, 0xCF8E6D, 0xCF8E6D, 0x6AAB73, 0x2AACB8, 0x7A7E85, 0x56A8F5, 0xB3AE60, 0xC77DBB },
      .tok = { TK(TYPE, BCBEC4), TK(ESCAPE, CF8E6D), TK(VARIABLE, BCBEC4), TK(TAG, D5B778), TK(ATTRIBUTE, BCBEC4),
               TK(HEADING, CF8E6D), TK(LINK, 548AF7), TK(INSERTED, 6AAB73) },
      .ansi = { 0x000000, 0xF0524F, 0x5C962C, 0xA68A0D, 0x3993D4, 0xA771BF, 0x00A3A3, 0x808080,
                0x595959, 0xFF4050, 0x4FC414, 0xE5BF00, 0x1FB0FF, 0xED7EED, 0x00E5E5, 0xFFFFFF } },

    /* GitHub (github.com/primer/github-vscode-theme, its "dark-default" and "light-default"; MIT). They set no
     * selection color: VS Code's default is used. */
    { "github-dark", "GitHub Dark", true,
      .frame = 0x010409, .card = 0x0D1117, .popup = 0x161B22,
      .text = 0xE6EDF3, .muted = 0x7D8590, .dim = 0x6E7681,
      .accent = 0x2F81F7, .accent_fill = 0x1F6FEB, .selection = 0x264F78,
      .gutter = 0x6E7681, .gutter_cur = 0xE6EDF3, .error = 0xF85149, .warning = 0xD29922,
      .git = { 0xD29922, 0x3FB950, 0xF85149, 0xDB6D28 },
      .syntax = { 0xE6EDF3, 0xFF7B72, 0x79C0FF, 0xA5D6FF, 0x79C0FF, 0x8B949E, 0xD2A8FF, 0xD2A8FF, 0x79C0FF },
      .tok = { TK(TYPE, FFA657), TK(ESCAPE, FF7B72), TK(VARIABLE, FFA657), TK(TAG, 7EE787), TK(ATTRIBUTE, 79C0FF),
               TK(HEADING, 79C0FF), TK(LINK, A5D6FF), TK(INSERTED, 3FB950) },
      .ansi = { 0x484F58, 0xFF7B72, 0x3FB950, 0xD29922, 0x58A6FF, 0xBC8CFF, 0x39C5CF, 0xB1BAC4,
                0x6E7681, 0xFFA198, 0x56D364, 0xE3B341, 0x79C0FF, 0xD2A8FF, 0x56D4DD, 0xFFFFFF } },
    { "github-light", "GitHub Light", false,
      .frame = 0xF6F8FA, .card = 0xFFFFFF, .popup = 0xFFFFFF,
      .text = 0x1F2328, .muted = 0x656D76, .dim = 0x8C959F,
      .accent = 0x0969DA, .accent_fill = 0x0969DA, .selection = 0xADD6FF,
      .gutter = 0x8C959F, .gutter_cur = 0x1F2328, .error = 0xCF222E, .warning = 0x9A6700,
      .git = { 0x9A6700, 0x1A7F37, 0xCF222E, 0xBC4C00 },
      .syntax = { 0x1F2328, 0xCF222E, 0x0550AE, 0x0A3069, 0x0550AE, 0x6E7781, 0x8250DF, 0x8250DF, 0x0550AE },
      .tok = { TK(TYPE, 953800), TK(ESCAPE, CF222E), TK(VARIABLE, 953800), TK(TAG, 116329), TK(ATTRIBUTE, 0550AE),
               TK(HEADING, 0550AE), TK(LINK, 0A3069), TK(INSERTED, 1A7F37) },
      .ansi = { 0x24292F, 0xCF222E, 0x116329, 0x4D2D00, 0x0969DA, 0x8250DF, 0x1B7C83, 0x6E7781,
                0x57606A, 0xA40E26, 0x1A7F37, 0x633C01, 0x218BFF, 0xA475F9, 0x3192AA, 0x8C959F } },

    /* Atom's One (github.com/atom/one-dark-syntax, one-light-syntax and their UI themes; MIT) */
    { "one-dark", "One Dark", true,
      .frame = 0x21252B, .card = 0x282C34, .popup = 0x2C313A,
      .text = 0xABB2BF, .muted = 0x9DA5B4, .dim = 0x5C6370,
      .accent = 0x61AFEF, .accent_fill = 0x4D78CC, .selection = 0x3E4451,
      .gutter = 0x4B5263, .gutter_cur = 0xABB2BF, .error = 0xE06C75, .warning = 0xD19A66,
      .git = { 0xE2C08D, 0x73C991, 0xE06C75, 0xC678DD },
      .syntax = { 0xABB2BF, 0xC678DD, 0x56B6C2, 0x98C379, 0xD19A66, 0x5C6370, 0x61AFEF, 0x56B6C2, 0xE06C75 },
      .tok = { TK(TYPE, E5C07B), TK(ESCAPE, 56B6C2), TK(VARIABLE, E06C75), TK(TAG, E06C75), TK(ATTRIBUTE, D19A66),
               TK(HEADING, E06C75), TK(EMPHASIS, C678DD), TK(STRONG, D19A66), TK(LINK, 61AFEF), TK(INSERTED, 98C379) },
      .ansi = { 0x282C34, 0xE06C75, 0x98C379, 0xE5C07B, 0x61AFEF, 0xC678DD, 0x56B6C2, 0xABB2BF,
                0x5C6370, 0xE06C75, 0x98C379, 0xE5C07B, 0x61AFEF, 0xC678DD, 0x56B6C2, 0xFFFFFF } },
    { "one-light", "One Light", false,
      .frame = 0xEAEAEB, .card = 0xFAFAFA, .popup = 0xFFFFFF,
      .text = 0x383A42, .muted = 0x696C77, .dim = 0xA0A1A7,
      .accent = 0x4078F2, .accent_fill = 0x526FFF, .selection = 0xE5E5E6,
      .gutter = 0x9D9D9F, .gutter_cur = 0x383A42, .error = 0xE45649, .warning = 0x986801,
      .git = { 0xC18401, 0x50A14F, 0xE45649, 0xA626A4 },
      .syntax = { 0x383A42, 0xA626A4, 0x0184BC, 0x50A14F, 0x986801, 0xA0A1A7, 0x4078F2, 0x0184BC, 0xE45649 },
      .tok = { TK(TYPE, C18401), TK(ESCAPE, 0184BC), TK(VARIABLE, E45649), TK(TAG, E45649), TK(ATTRIBUTE, 986801),
               TK(HEADING, E45649), TK(EMPHASIS, A626A4), TK(STRONG, 986801), TK(LINK, 4078F2), TK(INSERTED, 50A14F) },
      .ansi = { 0x383A42, 0xE45649, 0x50A14F, 0xC18401, 0x4078F2, 0xA626A4, 0x0184BC, 0xA0A1A7,
                0x696C77, 0xE45649, 0x50A14F, 0xC18401, 0x4078F2, 0xA626A4, 0x0184BC, 0xFAFAFA } },

    /* ---- popular editor themes ---- */

    /* Dracula (draculatheme.com/contribute, MIT): the spec's colors; the panels and menus as its VS Code theme */
    { "dracula", "Dracula", true,
      .frame = 0x21222C, .card = 0x282A36, .popup = 0x343746,
      .text = 0xF8F8F2, .muted = 0xB6B9CF, .dim = 0x6272A4,
      .accent = 0xBD93F9, .accent_fill = 0x7C5BC7, .selection = 0x44475A,
      .gutter = 0x6272A4, .gutter_cur = 0xF8F8F2, .error = 0xFF5555, .warning = 0xFFB86C,
      .git = { 0x8BE9FD, 0x50FA7B, 0xFF5555, 0xFFB86C },
      .syntax = { 0xF8F8F2, 0xFF79C6, 0x8BE9FD, 0xF1FA8C, 0xBD93F9, 0x6272A4, 0x50FA7B, 0x50FA7B, 0xF8F8F2 },
      .tok = { TK(TYPE, 8BE9FD), TK(ESCAPE, FF79C6), TK(VARIABLE, F8F8F2), TK(TAG, FF79C6), TK(ATTRIBUTE, 50FA7B),
               TK(HEADING, BD93F9), TK(EMPHASIS, F1FA8C), TK(STRONG, FFB86C), TK(LINK, 8BE9FD), TK(INSERTED, 50FA7B) },
      .ansi = { 0x21222C, 0xFF5555, 0x50FA7B, 0xF1FA8C, 0xBD93F9, 0xFF79C6, 0x8BE9FD, 0xF8F8F2,
                0x6272A4, 0xFF6E6E, 0x69FF94, 0xFFFFA5, 0xD6ACFF, 0xFF92DF, 0xA4FFFF, 0xFFFFFF } },

    /* Monokai (the classic TextMate theme as VS Code ships it, extensions/theme-monokai, MIT) */
    { "monokai", "Monokai", true,
      .frame = 0x1E1F1C, .card = 0x272822, .popup = 0x3E3D32,
      .text = 0xF8F8F2, .muted = 0xCFCFC2, .dim = 0x75715E,
      .accent = 0x66D9EF, .accent_fill = 0x75715E, .selection = 0x49483E,
      .gutter = 0x90908A, .gutter_cur = 0xC2C2BF, .error = 0xF92672, .warning = 0xFD971F,
      .git = { 0xE6DB74, 0xA6E22E, 0xF92672, 0xAE81FF },
      .syntax = { 0xF8F8F2, 0xF92672, 0x66D9EF, 0xE6DB74, 0xAE81FF, 0x88846F, 0xA6E22E, 0xA6E22E, 0xF8F8F2 },
      .tok = { TK(ESCAPE, AE81FF), TK(VARIABLE, F8F8F2), TK(TAG, F92672), TK(ATTRIBUTE, A6E22E), TK(HEADING, A6E22E),
               TK(EMPHASIS, E6DB74), TK(STRONG, FD971F), TK(LINK, 66D9EF), TK(INSERTED, A6E22E) },
      .ansi = { 0x333333, 0xC4265E, 0x86B42B, 0xB3B42B, 0x6A7EC8, 0x8C6BC8, 0x56ADBC, 0xE3E3DD,
                0x666666, 0xF92672, 0xA6E22E, 0xE2E22E, 0x819AFF, 0xAE81FF, 0x66D9EF, 0xF8F8F2 } },

    /* Solarized (ethanschoonover.com/solarized, MIT): the sixteen colors, used as its own Vim scheme does */
    { "solarized-dark", "Solarized Dark", true,
      .frame = 0x00212B, .card = 0x002B36, .popup = 0x073642,
      .text = 0x93A1A1, .muted = 0x839496, .dim = 0x586E75,
      .accent = 0x268BD2, .accent_fill = 0x1F6FA8, .selection = 0x274642,
      .gutter = 0x586E75, .gutter_cur = 0x93A1A1, .error = 0xDC322F, .warning = 0xB58900,
      .git = { 0x268BD2, 0x859900, 0xDC322F, 0xD33682 },
      .syntax = { 0x93A1A1, 0x859900, 0xB58900, 0x2AA198, 0xD33682, 0x586E75, 0x268BD2, 0xCB4B16, 0x93A1A1 },
      .tok = { TK(ESCAPE, DC322F), TK(VARIABLE, 268BD2), TK(TAG, 268BD2), TK(ATTRIBUTE, 93A1A1), TK(HEADING, CB4B16),
               TK(EMPHASIS, B58900), TK(STRONG, CB4B16), TK(LINK, 6C71C4), TK(INSERTED, 859900) },
      .ansi = { 0x073642, 0xDC322F, 0x859900, 0xB58900, 0x268BD2, 0xD33682, 0x2AA198, 0xEEE8D5,
                0x586E75, 0xCB4B16, 0x586E75, 0x657B83, 0x839496, 0x6C71C4, 0x93A1A1, 0xFDF6E3 } },
    { "solarized-light", "Solarized Light", false,
      .frame = 0xEEE8D5, .card = 0xFDF6E3, .popup = 0xFFFBEF,
      .text = 0x586E75, .muted = 0x657B83, .dim = 0x93A1A1,
      .accent = 0x268BD2, .accent_fill = 0x1F6FA8, .selection = 0xE4DDC8,
      .gutter = 0x93A1A1, .gutter_cur = 0x586E75, .error = 0xDC322F, .warning = 0xB58900,
      .git = { 0x268BD2, 0x859900, 0xDC322F, 0xD33682 },
      .syntax = { 0x586E75, 0x859900, 0xB58900, 0x2AA198, 0xD33682, 0x93A1A1, 0x268BD2, 0xCB4B16, 0x586E75 },
      .tok = { TK(ESCAPE, DC322F), TK(VARIABLE, 268BD2), TK(TAG, 268BD2), TK(ATTRIBUTE, 586E75), TK(HEADING, CB4B16),
               TK(EMPHASIS, B58900), TK(STRONG, CB4B16), TK(LINK, 6C71C4), TK(INSERTED, 859900) },
      .ansi = { 0x073642, 0xDC322F, 0x859900, 0xB58900, 0x268BD2, 0xD33682, 0x2AA198, 0xEEE8D5,
                0x002B36, 0xCB4B16, 0x586E75, 0x657B83, 0x839496, 0x6C71C4, 0x93A1A1, 0xFDF6E3 } },

    /* Nord (nordtheme.com, MIT): nord0..nord15 */
    { "nord", "Nord", true,
      .frame = 0x292E39, .card = 0x2E3440, .popup = 0x3B4252,
      .text = 0xD8DEE9, .muted = 0xAEB6C4, .dim = 0x616E88,
      .accent = 0x88C0D0, .accent_fill = 0x5E81AC, .selection = 0x434C5E,
      .gutter = 0x4C566A, .gutter_cur = 0xD8DEE9, .error = 0xBF616A, .warning = 0xEBCB8B,
      .git = { 0xEBCB8B, 0xA3BE8C, 0xBF616A, 0x5E81AC },
      .syntax = { 0xD8DEE9, 0x81A1C1, 0x8FBCBB, 0xA3BE8C, 0xB48EAD, 0x616E88, 0x88C0D0, 0xD08770, 0xD8DEE9 },
      .tok = { TK(ESCAPE, EBCB8B), TK(VARIABLE, D8DEE9), TK(TAG, 81A1C1), TK(ATTRIBUTE, 8FBCBB), TK(HEADING, 88C0D0),
               TK(EMPHASIS, EBCB8B), TK(STRONG, D08770), TK(LINK, 88C0D0), TK(INSERTED, A3BE8C) },
      .ansi = { 0x3B4252, 0xBF616A, 0xA3BE8C, 0xEBCB8B, 0x81A1C1, 0xB48EAD, 0x88C0D0, 0xE5E9F0,
                0x4C566A, 0xBF616A, 0xA3BE8C, 0xEBCB8B, 0x81A1C1, 0xB48EAD, 0x8FBCBB, 0xECEFF4 } },

    /* Gruvbox (github.com/morhetz/gruvbox, MIT): the medium contrast backgrounds, colors as its Vim scheme */
    { "gruvbox-dark", "Gruvbox Dark", true,
      .frame = 0x1D2021, .card = 0x282828, .popup = 0x3C3836,
      .text = 0xEBDBB2, .muted = 0xBDAE93, .dim = 0x928374,
      .accent = 0x83A598, .accent_fill = 0x076678, .selection = 0x504945,
      .gutter = 0x7C6F64, .gutter_cur = 0xFABD2F, .error = 0xFB4934, .warning = 0xFABD2F,
      .git = { 0x83A598, 0xB8BB26, 0xFB4934, 0xD3869B },
      .syntax = { 0xEBDBB2, 0xFB4934, 0xFE8019, 0xB8BB26, 0xD3869B, 0x928374, 0xB8BB26, 0x8EC07C, 0x83A598 },
      .tok = { TK(TYPE, FABD2F), TK(ESCAPE, FE8019), TK(VARIABLE, EBDBB2), TK(TAG, 83A598), TK(ATTRIBUTE, 8EC07C),
               TK(HEADING, B8BB26), TK(EMPHASIS, FABD2F), TK(STRONG, FE8019), TK(LINK, 83A598), TK(INSERTED, B8BB26) },
      .ansi = { 0x282828, 0xCC241D, 0x98971A, 0xD79921, 0x458588, 0xB16286, 0x689D6A, 0xA89984,
                0x928374, 0xFB4934, 0xB8BB26, 0xFABD2F, 0x83A598, 0xD3869B, 0x8EC07C, 0xEBDBB2 } },
    { "gruvbox-light", "Gruvbox Light", false,
      .frame = 0xEBDBB2, .card = 0xFBF1C7, .popup = 0xF9F5D7,
      .text = 0x3C3836, .muted = 0x665C54, .dim = 0x928374,
      .accent = 0x076678, .accent_fill = 0x076678, .selection = 0xD5C4A1,
      .gutter = 0xA89984, .gutter_cur = 0xB57614, .error = 0x9D0006, .warning = 0xB57614,
      .git = { 0x076678, 0x79740E, 0x9D0006, 0x8F3F71 },
      .syntax = { 0x3C3836, 0x9D0006, 0xAF3A03, 0x79740E, 0x8F3F71, 0x928374, 0x79740E, 0x427B58, 0x076678 },
      .tok = { TK(TYPE, B57614), TK(ESCAPE, AF3A03), TK(VARIABLE, 3C3836), TK(TAG, 076678), TK(ATTRIBUTE, 427B58),
               TK(HEADING, 79740E), TK(EMPHASIS, B57614), TK(STRONG, AF3A03), TK(LINK, 076678), TK(INSERTED, 79740E) },
      .ansi = { 0xFBF1C7, 0xCC241D, 0x98971A, 0xD79921, 0x458588, 0xB16286, 0x689D6A, 0x7C6F64,
                0x928374, 0x9D0006, 0x79740E, 0xB57614, 0x076678, 0x8F3F71, 0x427B58, 0x3C3836 } },

    /* Tokyo Night (github.com/folke/tokyonight.nvim, Apache-2.0; github.com/enkia/tokyo-night-vscode-theme, MIT):
     * the "night" and "day" styles */
    { "tokyo-night", "Tokyo Night", true,
      .frame = 0x16161E, .card = 0x1A1B26, .popup = 0x1F2335,
      .text = 0xC0CAF5, .muted = 0xA9B1D6, .dim = 0x565F89,
      .accent = 0x7AA2F7, .accent_fill = 0x3D59A1, .selection = 0x283457,
      .gutter = 0x3B4261, .gutter_cur = 0x737AA2, .error = 0xF7768E, .warning = 0xE0AF68,
      .git = { 0x7AA2F7, 0x9ECE6A, 0xF7768E, 0xBB9AF7 },
      .syntax = { 0xC0CAF5, 0xBB9AF7, 0x2AC3DE, 0x9ECE6A, 0xFF9E64, 0x565F89, 0x7AA2F7, 0xE0AF68, 0x73DACA },
      .tok = { TK(ESCAPE, 89DDFF), TK(VARIABLE, C0CAF5), TK(TAG, F7768E), TK(ATTRIBUTE, BB9AF7), TK(HEADING, 7AA2F7),
               TK(EMPHASIS, E0AF68), TK(STRONG, FF9E64), TK(LINK, 73DACA), TK(INSERTED, 9ECE6A) },
      .ansi = { 0x15161E, 0xF7768E, 0x9ECE6A, 0xE0AF68, 0x7AA2F7, 0xBB9AF7, 0x7DCFFF, 0xA9B1D6,
                0x414868, 0xF7768E, 0x9ECE6A, 0xE0AF68, 0x7AA2F7, 0xBB9AF7, 0x7DCFFF, 0xC0CAF5 } },
    { "tokyo-night-day", "Tokyo Night Day", false,
      .frame = 0xD0D5E3, .card = 0xE1E2E7, .popup = 0xE9E9EC,
      .text = 0x3760BF, .muted = 0x6172B0, .dim = 0x848CB5,
      .accent = 0x2E7DE9, .accent_fill = 0x2E7DE9, .selection = 0xB7C1E3,
      .gutter = 0xA8AECB, .gutter_cur = 0x6172B0, .error = 0xC64343, .warning = 0x8C6C3E,
      .git = { 0x2E7DE9, 0x587539, 0xF52A65, 0x9854F1 },
      .syntax = { 0x3760BF, 0x9854F1, 0x188092, 0x587539, 0xB15C00, 0x848CB5, 0x2E7DE9, 0x8C6C3E, 0x387068 },
      .tok = { TK(ESCAPE, 006A83), TK(VARIABLE, 3760BF), TK(TAG, F52A65), TK(ATTRIBUTE, 7847BD), TK(HEADING, 2E7DE9),
               TK(EMPHASIS, 8C6C3E), TK(STRONG, B15C00), TK(LINK, 387068), TK(INSERTED, 587539) },
      .ansi = { 0xE9E9ED, 0xF52A65, 0x587539, 0x8C6C3E, 0x2E7DE9, 0x9854F1, 0x007197, 0x6172B0,
                0xA1A6C5, 0xF52A65, 0x587539, 0x8C6C3E, 0x2E7DE9, 0x9854F1, 0x007197, 0x3760BF } },

    /* Catppuccin (catppuccin.com, MIT): the Mocha and Latte flavors, colors as its style guide gives them */
    { "catppuccin-mocha", "Catppuccin Mocha", true,
      .frame = 0x181825, .card = 0x1E1E2E, .popup = 0x313244,
      .text = 0xCDD6F4, .muted = 0xA6ADC8, .dim = 0x6C7086,
      .accent = 0xCBA6F7, .accent_fill = 0x8839EF, .selection = 0x3E4058,
      .gutter = 0x45475A, .gutter_cur = 0xB4BEFE, .error = 0xF38BA8, .warning = 0xF9E2AF,
      .git = { 0xF9E2AF, 0xA6E3A1, 0xF38BA8, 0xCBA6F7 },
      .syntax = { 0xCDD6F4, 0xCBA6F7, 0xF38BA8, 0xA6E3A1, 0xFAB387, 0x9399B2, 0x89B4FA, 0xFAB387, 0xB4BEFE },
      .tok = { TK(TYPE, F9E2AF), TK(ESCAPE, F5C2E7), TK(VARIABLE, CDD6F4), TK(TAG, 89B4FA), TK(ATTRIBUTE, F9E2AF),
               TK(HEADING, F38BA8), TK(EMPHASIS, F9E2AF), TK(STRONG, FAB387), TK(LINK, B4BEFE), TK(INSERTED, A6E3A1) },
      .ansi = { 0x45475A, 0xF38BA8, 0xA6E3A1, 0xF9E2AF, 0x89B4FA, 0xF5C2E7, 0x94E2D5, 0xBAC2DE,
                0x585B70, 0xF38BA8, 0xA6E3A1, 0xF9E2AF, 0x89B4FA, 0xF5C2E7, 0x94E2D5, 0xA6ADC8 } },
    { "catppuccin-latte", "Catppuccin Latte", false,
      .frame = 0xDCE0E8, .card = 0xEFF1F5, .popup = 0xE6E9EF,
      .text = 0x4C4F69, .muted = 0x6C6F85, .dim = 0x9CA0B0,
      .accent = 0x8839EF, .accent_fill = 0x8839EF, .selection = 0xCCD0DA,
      .gutter = 0x8C8FA1, .gutter_cur = 0x7287FD, .error = 0xD20F39, .warning = 0xDF8E1D,
      .git = { 0xDF8E1D, 0x40A02B, 0xD20F39, 0x8839EF },
      .syntax = { 0x4C4F69, 0x8839EF, 0xD20F39, 0x40A02B, 0xFE640B, 0x7C7F93, 0x1E66F5, 0xFE640B, 0x7287FD },
      .tok = { TK(TYPE, DF8E1D), TK(ESCAPE, EA76CB), TK(VARIABLE, 4C4F69), TK(TAG, 1E66F5), TK(ATTRIBUTE, DF8E1D),
               TK(HEADING, D20F39), TK(EMPHASIS, DF8E1D), TK(STRONG, FE640B), TK(LINK, 7287FD), TK(INSERTED, 40A02B) },
      .ansi = { 0x5C5F77, 0xD20F39, 0x40A02B, 0xDF8E1D, 0x1E66F5, 0xEA76CB, 0x179299, 0xACB0BE,
                0x6C6F85, 0xD20F39, 0x40A02B, 0xDF8E1D, 0x1E66F5, 0xEA76CB, 0x179299, 0xBCC0CC } },
};

#define NSPECS ((int)(sizeof SPECS / sizeof SPECS[0]))

static kit_theme_tokens built[NSPECS];

static void fill(kit_theme_tokens *t, const spec *s) {
    memset(t, 0, sizeof *t);
    strcpy(t->id, s->id);
    strcpy(t->name, s->name);
    t->dark = s->dark;
    t->tinted_tab = true;
    t->frame = kit_rgb_hex(s->frame); t->card = kit_rgb_hex(s->card); t->popup = kit_rgb_hex(s->popup);
    t->text = kit_rgb_hex(s->text); t->text_muted = kit_rgb_hex(s->muted); t->text_dim = kit_rgb_hex(s->dim);
    t->accent = kit_rgb_hex(s->accent); t->accent_fill = kit_rgb_hex(s->accent_fill); t->selection = kit_rgb_hex(s->selection);
    t->gutter[0] = kit_rgb_hex(s->gutter); t->gutter[1] = kit_rgb_hex(s->gutter_cur);
    t->error = kit_rgb_hex(s->error); t->warning = kit_rgb_hex(s->warning);
    for (int i = 0; i < KIT_GIT_COUNT; i++) t->git[i] = kit_rgb_hex(s->git[i]);
    for (int i = 0; i < KIT_SC_COUNT; i++) t->syntax[i] = kit_rgb_hex(s->syntax[i]);
    for (int i = 0; i < KIT_TOKEN_COLORS; i++)
        if (s->tok[i]) t->tok[i] = kit_rgb_hex(s->tok[i]);   /* else alpha 0: the shared syntax color */
    for (int i = 0; i < 16; i++) t->ansi[i] = kit_rgb_hex(s->ansi[i]);
}

int yc_themes_more(const kit_theme_tokens **out) {
    static bool ready;
    if (!ready) {
        ready = true;
        for (int i = 0; i < NSPECS; i++) fill(&built[i], &SPECS[i]);
    }
    *out = built;
    return NSPECS;
}
