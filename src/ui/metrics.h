/* Sizes in logical points, Winc's (https://github.com/DEEIX-AI/Winc,
 * crates/winc-app/src/theme.rs and layout/workspace/sidebar.rs, Apache-2.0),
 * so the window lines up with its screenshots pixel for pixel. */
#ifndef YC_METRICS_H
#define YC_METRICS_H

#define UI_FONT            13.0f   /* interface text */
#define UI_FONT_SMALL      12.0f   /* secondary text */
#define UI_FONT_INITIALS   10.0f   /* the project badge */
#define UI_LINE_HEIGHT     20.0f   /* 13 pt text; code: 12 * 20 / 13 rounded = 18 */
/* the code font and its line follow Editor > Font Size (ui/settings.c): 12 and 18 by default */
extern float ui_code_font, ui_code_line;
#define UI_CODE_FONT       ui_code_font
#define UI_CODE_LINE       ui_code_line

#define UI_TOP_BAR         40.0f   /* the cards' first row: window buttons, sidebar toggle, view switch, tabs */
#define UI_WIN_TITLEBAR    34.0f   /* Windows & Linux: integrated title bar above the cards (logo, nav, drag, - [] x) */
#define UI_MARGIN           6.0f   /* window edge to the cards (top, left, right) */
#ifndef __APPLE__
#define UI_TOP_INSET       UI_WIN_TITLEBAR
#else
#define UI_TOP_INSET       UI_MARGIN
#endif
#define UI_GAP              6.0f   /* between the two cards; the sidebar's resize handle lives here */
#define UI_TOP_BAR_END     (UI_MARGIN + UI_TOP_BAR)
#define UI_STATUS          26.0f   /* the status bar, under the cards */
#define UI_SIDEBAR_HEADER  32.0f   /* project, branch and the view's tools */
#define UI_SIDEBAR_GAP      8.0f
#define UI_PANEL_WIDTH    300.0f   /* sidebar width, window edge to the middle of the gap */
#define UI_PANEL_MIN      260.0f   /* Winc's 230 holds three view segments; ours has four */
#define UI_TREE_ROW        24.0f
#define UI_TREE_INDENT     16.0f
#define UI_TAB_HEIGHT      26.0f
#define UI_TAB_GAP          4.0f
#define UI_TAB_INSET       ((UI_TOP_BAR - UI_TAB_HEIGHT) / 2.0f)
#define UI_TAB_MAX        180.0f
#define UI_TAB_MIN         80.0f
#define UI_BAR_HEIGHT      36.0f   /* input bars over the editor; the composer's single line */
#define UI_BUTTON          28.0f
#define UI_BUTTON_SMALL    24.0f
#define UI_BUTTON_GAP       2.0f
#define UI_RADIUS_ROW       6.0f
#define UI_RADIUS_TAB       8.0f
#define UI_RADIUS_POPUP     8.0f
#define UI_RADIUS_BAR      10.0f
#define UI_RADIUS_CARD     12.0f
#define UI_RADIUS_ISLAND   10.0f
#define UI_RADIUS_SELECTION 4.0f
#define UI_GUTTER_PADDING  18.0f
#define UI_TEXT_PAD         8.0f
#define UI_SCROLLBAR_HIT   12.0f
#define UI_SCROLLBAR_THUMB  6.0f
#define UI_SCROLLBAR_INSET  1.0f
#define UI_SEGMENT_W       28.0f   /* the sidebar's view switch */
#define UI_SEGMENT_H       22.0f
#define UI_SEGMENT_SPACING  2.0f
#define UI_SEGMENT_GAP      6.0f
#define UI_TRAFFIC_LEFT    (UI_MARGIN + 14.0f)   /* macOS: the close button's left edge */
#define UI_NAME_FADE       20.0f   /* names that do not fit fade out over this width */

#endif
