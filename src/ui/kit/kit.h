/* ycode's components over CUI: the pieces the views share, each drawing from the theme (theme.h's
 * palette through ui_pal, metrics.h's sizes), so a part looks the same wherever it is and follows a
 * theme switch. Views build rows, fields, buttons, headers and popovers from here instead of
 * painting their own; CUI's own widgets are for what this does not cover.
 *
 *   kit.c      rows (their band), group headers (a chevron turning as they open, a check box, a count),
 *              fields with toggles in them, text buttons, the small tool buttons, cards and popovers
 *   widgets.c  text, menus (a menu, its items, a dropdown, a context menu), dialogs, tooltips,
 *              separators, toasts, spinners, badges, empty states, inputs, check boxes, icon buttons
 *   controls.c a switch, a stepper, a segmented control, a select, a modal card, a page's sections and
 *              setting rows, a page list's rows (the settings window's, Winc's settings card)
 *   loaders.c  loaders (dots, bars, pulse, orbit, grid) and the running glow round the composer
 *   charts.c   a figure's tile, stacked bars with a rate over them, a calendar's heat map, a meter (the Usage page)
 *
 * Views use these, not CUI's widgets. What they may use from CUI directly: layout (cui_row,
 * cui_column, cui_box, cui_gap, cui_scroll, cui_virtual_list), cui_canvas and drawing inside a
 * canvas, and the rich parts ycode does not restyle: cui_markdown, the composer, cui_code_editor,
 * cui_selectable, cui_diff_view. tests/run.sh fails when a view calls another CUI widget.
 *
 * The looks follow Winc's (crates/winc-app/src/view.rs draw_button, draw_toggle, field_box,
 * draw_card; view/workspace/sidebar.rs rows; Apache-2.0). */
#ifndef YC_KIT_H
#define YC_KIT_H

#include <cui/cui.h>
#include "ui/look/theme.h"   /* yc_color: kit_item_color */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- rows ---- */

/* a group's rows are a level in from its header (kit_group): their content starts KIT_CHILD_INDENT
 * further right than the header's, their band where the header's is (the files tree's indent) */
#define KIT_CHILD_INDENT 16.0f

/* The one look of an item (a list's row, a picker's row, a menu's item; look.c gives menus the same):
 * - hovered, or a menu's current item (the pointer and the keys share it): the hover tint
 * - selected, the current one of its list (the tree's file, the shown thread, the picker's row the
 *   keys are on, the current branch): the accent's tint, lighter when the list does not have the keys
 * Selected wins over hovered. A pressed or open button (a toggle, a menu's trigger) is not an item:
 * it keeps selected_inactive. Alpha 0: nothing to draw. */
yc_color kit_item_color(bool selected, bool focused, bool hovered);
/* an item's band in its own rectangle, a pixel above and below (rows in a popup, which pads them) */
void kit_item_band(cui_ctx *ui, cui_rect r, bool selected, bool focused, bool hovered);
/* a list row's band: as kit_item_band, 8 in from the row's ends (rows in a card) */
void kit_row_band(cui_ctx *ui, cui_rect row, bool selected, bool focused, bool hovered);

/* a list that opens and closes in 160 ms (Winc's TREE_ANIMATION): ask the progress once a frame,
 * then draw its rows inside begin and end while begin returns true (full_h: their height when open) */
float kit_fold_progress(cui_ctx *ui, const char *id, bool open);
/* a large change of layout (a pane maximized and restored): 220 ms on an ease that starts gently
 * and slows into place, where the fold's spring would jump most of the way in its first frames */
float kit_ease_progress(cui_ctx *ui, const char *id, bool open);
/* how opaque the part a growing pane squeezes out is: gone by two thirds of the way */
float kit_squeeze_opacity(float progress);
bool kit_fold_begin(cui_ctx *ui, float progress, bool open, float full_h);
void kit_fold_end(cui_ctx *ui);

/* A group's header: its chevron (turning as the group opens), a check box (box: -1 off, 0 some,
 * 1 on, KIT_NO_BOX none), its title, and its count at the right (plain, or in a pill).
 * kit_group returns what was clicked (KIT_HIT_*), and in *fold how open the group is, 0..1, for
 * kit_fold_begin over its rows (its fold id is the header's plus "-fold"). */
enum { KIT_NO_BOX = 2 };
enum { KIT_HIT_NONE = 0, KIT_HIT_ROW, KIT_HIT_BOX };
typedef struct kit_group_opts {
    int _;
    const char *title, *count;
    int box;                     /* KIT_NO_BOX (2) none */
    float chevron_x, box_x;      /* from the row's left: the chevron's center, the box's center (0: 22, 37) */
    bool count_pill;             /* the count in a pill (the branch card's), else dim text */
    bool muted_title;            /* the title in the dim color (the branch card's), else muted */
    float height;                /* 0: UI_TREE_ROW */
} kit_group_opts;
int kit_group_ex(cui_ctx *ui, const char *id, bool open, float *fold, const kit_group_opts *o);
#define kit_group(ui, id, open, fold, ...) kit_group_ex((ui), (id), (open), (fold), &(kit_group_opts){ ._ = 0, __VA_ARGS__ })

/* ---- fields ---- */

/* a field's box (Winc's field_box): no border, a light neutral over the card; with the keyboard, the
 * editor's color in a one-pixel accent ring. Its text: a bare CUI input; toggles go beside it. */
void kit_field_begin(cui_ctx *ui, const char *id, bool focused, float height);
void kit_field_end(cui_ctx *ui);
/* the field's text, filling the rest of the box; *focused follows it (set from the keyboard's owner) */
int kit_field_text(cui_ctx *ui, const char *id, char *buf, size_t cap, const char *placeholder, bool autofocus, float height, bool *focused);

/* ---- buttons ---- */

enum { KIT_BUTTON_TINTED = 0, KIT_BUTTON_NEUTRAL, KIT_BUTTON_GHOST, KIT_BUTTON_PRIMARY, KIT_BUTTON_DANGER };
/* a text button 26 high (Winc's commit buttons): tinted, the accent at 20% with the accent's text;
 * neutral, a light neutral; ghost, nothing until hovered; primary, the accent with its text (a
 * dialog's answer); danger, the error color tinted. Disabled: dimmed, no hover. */
bool kit_button(cui_ctx *ui, const char *id, const char *label, int style, bool enabled);
bool kit_button_ex(cui_ctx *ui, const char *id, const char *label, int style, bool enabled, const char *tip);   /* with a tooltip */

/* the small buttons of fields, bars and panels (Winc's toggles and buttons): a toggle on takes the
 * selection's tint and its mark the accent; hovered, a light layer. turn: a chevron's, 0 right 1 down */
enum { KIT_TOOL_CHEVRON, KIT_TOOL_CASE, KIT_TOOL_WORD, KIT_TOOL_REGEX, KIT_TOOL_FILTER, KIT_TOOL_REPLACE, KIT_TOOL_REPLACE_ALL,
       KIT_TOOL_IGNORED, KIT_TOOL_UP, KIT_TOOL_DOWN, KIT_TOOL_CLOSE, KIT_TOOL_PLUS };
bool kit_tool(cui_ctx *ui, const char *id, int kind, bool on, bool enabled, float turn, const char *tip, float w, float h);

/* a compact picker button for a bar of them (the composer's agent, mode, model, level): an agent's or
 * model maker's mark (look/brandicons.h, none when unknown), the label muted (the text's color hovered
 * or open), a small chevron; 24 high, 6 at the sides. join: 1 the left part of a pair, 2 the right one:
 * flush, a thin line between, each part its own button (its own hover, its own menu). */
enum { KIT_CHIP_ALONE = 0, KIT_CHIP_LEFT, KIT_CHIP_RIGHT };
/* a project's tile (batch 14 D2; tile.c, tilefx.h): its initials on its badge color, its state (TILE_*) as a badge, a dot
 * or a turning ring, a change of it played once. kit_tile_prepare in the build (its state noted, its animation's phase
 * taken, the next frame asked for while it moves), then kit_tile_paint in a paint callback given a copy */
enum { KIT_TILE_SOLID = 0, KIT_TILE_PLAIN, KIT_TILE_GRADIENT };   /* kit_tile.look: a project without a picture */
typedef struct kit_tile {
    int64_t key;               /* the project: its animations remembered by it */
    unsigned parts;            /* what it shows: TILE_BIT(TILE_*)s (ui/kit/tilefx.h tile_parts), each in its own place */
    int count;                 /* TILE_WAITING: the number on its badge */
    int color;                 /* its badge color, 0..YC_BADGE_COLORS-1 */
    int look;                  /* KIT_TILE_SOLID, _PLAIN, _GRADIENT (PREF_DOCK_TILES) */
    char initials[44];         /* its letters, or the person's name for it (up to YC_TILE_LABEL characters, wrapped to fit) */
    bool active, hovered;
    bool bar;                  /* active shown as a short bar under it (the bottom Dock, 12-14), not a ring round it */
    float press;               /* 0..1: pressed, a little smaller */
    float dx, dy;              /* drawn this far from its place (12-15: gliding into a new place after a drag) */
    bool gap;                  /* its place kept empty: it is being dragged, drawn at the pointer instead (12-15) */
    cui_color under;           /* what it sits on (the badge's and dot's outlines), alpha 0: the window's frame */
    cui_texture picture;       /* its picture (batch 14 D6), in place of its initials; 0 none */
    bool has_picture;
    int fx; float fx_t; double clock;   /* (kit_tile_prepare's; clock: seconds, for the running spinner) */
} kit_tile;
void kit_tile_prepare(cui_ctx *ui, kit_tile *t);
void kit_tile_paint(cui_ctx *ui, const kit_tile *t, cui_rect r);   /* r: its square's place, the ring and badge reach a little out */
void kit_tile_forget(int64_t key);                                  /* the project went */
void kit_tile_test(int *moving, int *asked);
/* the projects' Dock along the status bar (batch 14 D3; CUI's dock, steady): tiles that grow under the pointer, within
 * max_width, scrolling past the smallest; kit_dock_tile is true when its tile is clicked */
typedef struct kit_dock_opts { int _; float size, max_width; bool scroll, hold; float hold_x; } kit_dock_opts;   /* hold: grown about hold_x (a menu open) */
void kit_dock_begin(cui_ctx *ui, const char *id, const kit_dock_opts *o);
bool kit_dock_tile(cui_ctx *ui, const kit_tile *t, const char *label);
bool kit_dock_add(cui_ctx *ui, const char *label);   /* a "+" after the tiles (an outlined square, label its tooltip); true when clicked */
void kit_dock_end(cui_ctx *ui);   /* self test: tiles prepared mid-animation, wakeups asked for, since the last call */

/* a role's avatar (batch 8 J1): a circle in a badge color, an agent's mark or a first character on it */
typedef struct kit_avatar { bool on; int color; char glyph[8]; char brand[64]; } kit_avatar;   /* color 0..YC_BADGE_COLORS-1; brand an agent id's mark ("" glyph) */
void kit_paint_avatar(cui_ctx *ui, const kit_avatar *a, float cx, float cy, float d);
int kit_test_avatars(bool reset);   /* self test: avatars painted since the last reset */

typedef struct kit_chip_opts {
    int _;
    const char *label;
    const char *brand;           /* an agent id or a model name for its mark; NULL none */
    const kit_avatar *avatar;    /* a role's avatar in the mark's place (copied) */
    bool chevron, open;          /* open: its menu is (the pressed look) */
    bool inert;                  /* only shown: no hover, not clicked */
    int join;
    const char *tip;
} kit_chip_opts;
bool kit_chip_ex(cui_ctx *ui, const char *id, const kit_chip_opts *o);
#define kit_chip(ui, id, ...) kit_chip_ex((ui), (id), &(kit_chip_opts){ ._ = 0, __VA_ARGS__ })

/* ---- cards and popovers ---- */

/* a floating card (Winc's draw_card): a soft shadow, a thin border, the popup color; k fades it (0..1) */
void kit_card(cui_ctx *ui, cui_rect r, float radius, float k);

/* A popover in the one look every floating panel has (the popup color, its border, radius 8, the
 * floating shadow), placed under the part before it or by `anchor`. It closes when the pointer is
 * pressed elsewhere or the keyboard goes elsewhere (another part, another window), unless
 * `keep_open`. Opened and closed with cui_popover_open / _close / _toggle on the same id. */
typedef struct kit_popover_opts {
    int _;
    cui_placement placement;
    float width, pad, gap;       /* gap: between its children, 0 none (rows sit flush, as in a menu) */
    float max_height;            /* how high it may grow as its content does; 0: 420 */
    cui_rect anchor;             /* w > 0: placed by this rectangle (window coordinates) */
    bool keep_open;              /* stays open when the keyboard or the window's focus goes elsewhere */
    bool hover;                  /* a hover card on `anchor`: open while the pointer is on it or on the card (CUI cui_popover_opts.hover) */
    cui_color border;            /* a.a 0: the usual border; else this color (a problem's level) */
    bool bare;                   /* no panel around it: the content draws its own (the project Dock) */
} kit_popover_opts;
bool kit_popover_begin_ex(cui_ctx *ui, const char *id, const kit_popover_opts *o);
void kit_popover_end(cui_ctx *ui);
#define kit_popover(ui, id, ...) for (int kit__p = kit_popover_begin_ex((ui), (id), &(kit_popover_opts){ ._ = 0, __VA_ARGS__ }); kit__p; kit__p = 0, kit_popover_end(ui))

/* ---- widgets (widgets.c) ---- */

/* text: the interface's 13 (small: 12), in a tone of the theme */
enum { KIT_TONE_TEXT = 0, KIT_TONE_MUTED, KIT_TONE_DIM, KIT_TONE_WARNING, KIT_TONE_ERROR, KIT_TONE_ACCENT, KIT_TONE_ADDED, KIT_TONE_DELETED };
typedef struct kit_text_opts {
    int _;
    int tone;
    bool small, mono, medium;    /* 12; the code font; the medium weight (a title) */
    bool fill, nowrap, center;   /* as wide as its row (wrapping in it); one line; centered */
    bool anywhere;               /* a long word (a command, a path) breaks at the edge instead of widening what holds it */
} kit_text_opts;
void kit_text_ex(cui_ctx *ui, const char *text, const kit_text_opts *o);
/* a token count with its unit: 980, 9.8K, 105K, 1.5M (CLAUDE.md: every view shows token counts this way) */
void kit_count_text(char *out, size_t cap, long long n);
/* a time taken: "45s", "3m 10s" */
void kit_duration_text(char *out, size_t cap, int secs);
#define kit_text(ui, text, ...) kit_text_ex((ui), (text), &(kit_text_opts){ ._ = 0, __VA_ARGS__ })

/* menus, all in the menu look (look.c: rows 24, no motion). A menu is a popover opened by its id;
 * kit_dropdown is a button with its menu; kit_context_menu opens on a right click on the part
 * before it. Items: keys from the shortcut table (UI_K_*, -1 none) or a text at the right. */
typedef struct kit_menu_opts {
    int _;
    cui_placement placement;
    float width;
    cui_rect anchor;             /* w > 0: placed by this rectangle */
    bool motion;                 /* opens and closes with motion (the menu look is instant): the composer's pickers */
} kit_menu_opts;
bool kit_menu_begin_ex(cui_ctx *ui, const char *id, const kit_menu_opts *o);
void kit_menu_end(cui_ctx *ui);
#define kit_menu(ui, id, ...) for (int kit__m = kit_menu_begin_ex((ui), (id), &(kit_menu_opts){ ._ = 0, __VA_ARGS__ }); kit__m; kit__m = 0, kit_menu_end(ui))

typedef struct kit_dropdown_opts {
    int _;
    const char *label;           /* a ghost text button with a chevron; NULL: an icon button */
    const char *icon;            /* a CUI icon (CUI_ICON_*) for the icon button */
    const char *tip;
    cui_placement placement;
    float width;
} kit_dropdown_opts;
bool kit_dropdown_begin_ex(cui_ctx *ui, const char *id, const kit_dropdown_opts *o);
/* a form's choice: a framed field as wide as its row, the value at the left, a chevron at the right, its menu under it
 * as wide as it (the caller adds kit_menu_items, then kit_menu_end) */
bool kit_select_field_begin(cui_ctx *ui, const char *id, const char *value);
#define kit_select_field(ui, id, value) for (int kit__sf = kit_select_field_begin((ui), (id), (value)); kit__sf; kit__sf = 0, kit_menu_end(ui))
#define kit_dropdown(ui, id, ...) for (int kit__d = kit_dropdown_begin_ex((ui), (id), &(kit_dropdown_opts){ ._ = 0, __VA_ARGS__ }); kit__d; kit__d = 0, kit_menu_end(ui))

bool kit_context_menu_begin(cui_ctx *ui, const char *id);
#define kit_context_menu(ui, id) for (int kit__c = kit_context_menu_begin((ui), (id)); kit__c; kit__c = 0, kit_menu_end(ui))

typedef struct kit_menu_item_opts {
    int _;
    const char *icon;            /* a CUI icon */
    int keys;                    /* UI_K_*: its keys at the right; 0 (UI_K_NONE) none */
    const char *shortcut;        /* a text at the right instead (an agent's detail, a count) */
    bool checked, disabled, danger;
    const char *brand;           /* an agent's id: its mark (a profile's base's) in the icon's place, a terminal icon when it has none */
    int badge;                   /* 1..YC_BADGE_COLORS: a swatch of that badge color in the icon's place (a role's color) */
    const kit_avatar *avatar;    /* a role's avatar in the icon's place (copied) */
} kit_menu_item_opts;
bool kit_menu_item_ex(cui_ctx *ui, const char *label, const kit_menu_item_opts *o);
#define kit_menu_item(ui, label, ...) kit_menu_item_ex((ui), (label), &(kit_menu_item_opts){ ._ = 0, __VA_ARGS__ })
void kit_menu_separator(cui_ctx *ui);
void kit_menu_keep_check_column(cui_ctx *ui);   /* a long menu of rows in view only: its labels do not move when the checked one is away */

/* a dialog (modal, the window dimmed); its footer holds kit_buttons, the answer last */
typedef struct kit_dialog_opts { int _; float width; const char *description; } kit_dialog_opts;
bool kit_dialog_begin_ex(cui_ctx *ui, const char *title, bool *open, const kit_dialog_opts *o);
void kit_dialog_end(cui_ctx *ui);
void kit_dialog_footer_begin(cui_ctx *ui);
void kit_dialog_footer_end(cui_ctx *ui);
#define kit_dialog(ui, title, open, ...) for (int kit__g = kit_dialog_begin_ex((ui), (title), (open), &(kit_dialog_opts){ ._ = 0, __VA_ARGS__ }); kit__g; kit__g = 0, kit_dialog_end(ui))
#define kit_dialog_footer(ui) for (int kit__f = (kit_dialog_footer_begin(ui), 1); kit__f; kit__f = 0, kit_dialog_footer_end(ui))
/* a body drawn in a dialog or in a panel (the bot page): its buttons in the dialog's footer, or a row at the right */
void kit_actions_begin(cui_ctx *ui, bool dialog);
void kit_actions_end(cui_ctx *ui, bool dialog);
#define kit_actions(ui, dialog) for (int kit__a = (kit_actions_begin((ui), (dialog)), 1); kit__a; kit__a = 0, kit_actions_end((ui), (dialog)))

/* a tooltip on the part before it (keys: UI_K_*, 0 none); one over a rectangle (a part in a canvas) */
void kit_tooltip(cui_ctx *ui, const char *text, int keys);
void kit_tooltip_rect(cui_ctx *ui, const char *text, int keys, cui_rect r);
/* a card of rich content while the pointer rests on a rectangle (a part painted in a canvas: the status bar's), a
 * tooltip's place when one line is not enough; its body between begin (true: built this frame) and end */
bool kit_hover_card_rect_begin(cui_ctx *ui, const char *id, cui_rect r, float width);
void kit_hover_card_rect_end(cui_ctx *ui);
#define kit_hover_card_rect(ui, id, r, width) for (int kit__h = kit_hover_card_rect_begin((ui), (id), (r), (width)); kit__h; kit__h = 0, kit_hover_card_rect_end(ui))

void kit_separator(cui_ctx *ui);                       /* a 1 px line across, the border color */
void kit_toast(cui_ctx *ui, const char *text, int tone);   /* tone: 0 info, 1 success, 2 danger */
/* an info toast with a line under its title (NULL none) and a button; up seconds (< 0: until closed). Returns its handle:
 * kit_toast_clicked(handle), asked each frame after, is true once when its button was pressed */
int kit_toast_action(cui_ctx *ui, const char *title, const char *description, const char *action, float seconds);
bool kit_toast_clicked(cui_ctx *ui, int handle);
void kit_toast_dismiss(cui_ctx *ui, int handle);   /* it goes (its motion out) */
void kit_spinner(cui_ctx *ui, float size);
/* loaders (loaders.c): small drawn marks that say work goes on, each fitting a kind of wait. kit_loader is one of its
 * own (size: its height, 14 when 0; dots are wider: kit_loader_width); kit_paint_loader draws one into r inside
 * another canvas. Both ask for frames while drawn and hold still with the Animations setting off. Not for data on
 * its way: that is a skeleton (kit_skeleton). */
enum { KIT_LOADER_DOTS, KIT_LOADER_BARS, KIT_LOADER_PULSE, KIT_LOADER_ORBIT, KIT_LOADER_GRID };
typedef struct kit_loader_opts { int _; cui_color color; } kit_loader_opts;   /* color: text_muted when unset */
void kit_loader_ex(cui_ctx *ui, int style, float size, const kit_loader_opts *o);
#define kit_loader(ui, style, size, ...) kit_loader_ex((ui), (style), (size), &(kit_loader_opts){ ._ = 0, __VA_ARGS__ })
float kit_loader_width(int style, float size);
void kit_paint_loader(cui_ctx *ui, cui_rect r, int style, cui_color c, double now);
/* the running glow (loaders.c): a band of light going slowly round what is built inside, over its
 * border (radius: its corners), the pointer going through to it; k 0..1 its strength (eased by the caller, 0 none) */
void kit_glow_begin(cui_ctx *ui);
void kit_glow_end(cui_ctx *ui, const char *id, float k, float radius);
int kit_glow_test_full(void);   /* self test: frames drawn at full strength so far */
/* the same light painted on a rounded rectangle's outline, in a paint callback (a project tile running): k its strength,
 * t the clock in seconds, lap seconds a lap round it whatever its size (0: 12; a share of the way, so a box changing
 * size carries the light, tilefx.h tile_beam_along), reach how far the lit stretch goes (0: 70) */
typedef struct kit_glow_look { float k, lap, reach; double t; } kit_glow_look;
void kit_glow_paint(cui_ctx *ui, cui_rect r, float radius, const kit_glow_look *look);
#define kit_glow(ui, id, k, radius) for (int kit__gl = (kit_glow_begin(ui), 1); kit__gl; kit__gl = 0, kit_glow_end((ui), (id), (k), (radius)))
void kit_alert(cui_ctx *ui, const char *title, const char *description, int tone);   /* a boxed message (description NULL none); tone KIT_TONE_WARNING, _ERROR (with its mark) or another (neutral) */
void kit_menu_label(cui_ctx *ui, const char *text);        /* a small heading among a menu's items */
void kit_shimmer(cui_ctx *ui, const char *text);           /* the interface's text with a light passing over it (work going on) */
/* paint helpers (S2: the thread list's and the chat's running rows): a lighter band sweeping over text drawn from x,
 * span wide in line: draw(ui, color, u) paints the text in a color, called again for each slice under a clip; and a
 * fade into `under` over the last width px before right (text that does not fit) */
void kit_paint_sweep(cui_ctx *ui, cui_rect line, float x, float span, float size, double now, void (*draw)(cui_ctx *ui, cui_color c, void *u), void *u);
void kit_paint_fade_edge(cui_ctx *ui, cui_rect line, float right, float width, yc_color under);
void kit_badge(cui_ctx *ui, const char *text, const char *icon);   /* a small label with a CUI icon */
/* a centered message where a view has nothing to show; with an action, true when it was clicked */
bool kit_empty(cui_ctx *ui, const char *title, const char *icon, const char *description, const char *action);

/* text input: one line in a box of the view's own (kit_field_begin), or framed (a dialog's) */
typedef struct kit_input_opts {
    int _;
    const char *placeholder;
    bool autofocus, framed, disabled;
    bool password;               /* dots, with an eye to show it (a key) */
    float height;                /* 0: 24 */
} kit_input_opts;
int kit_input_ex(cui_ctx *ui, const char *id, char *buf, size_t cap, const kit_input_opts *o);
#define kit_input(ui, id, buf, cap, ...) kit_input_ex((ui), (id), (buf), (cap), &(kit_input_opts){ ._ = 0, __VA_ARGS__ })
int kit_textarea_ex(cui_ctx *ui, const char *id, char *buf, size_t cap, const kit_input_opts *o);
#define kit_textarea(ui, id, buf, cap, ...) kit_textarea_ex((ui), (id), (buf), (cap), &(kit_input_opts){ ._ = 0, __VA_ARGS__ })

/* Placeholder rows while something loads: n rows of `row_h` with grey bars of varied length, breathing
 * slowly. They show once `since` (when the loading began, cui_time) is 150 ms old, so a quick answer
 * where something was shown before shows no flash (the view holds what it had meanwhile, or keeps the
 * space). A place that was empty anyway (the first look at start, a restored session, a list with
 * nothing yet) passes KIT_AT_ONCE(since): they show from its first frame on. indent: the bars' left. */
#define KIT_AT_ONCE(since) ((since) - 0.2)   /* a third in on its first frame, whole 100 ms later */
void kit_skeleton(cui_ctx *ui, const char *id, int n, float row_h, float indent, double since);
/* The same, filling a box of the content's shape: code lines with their numbers (a file being read),
 * text lines (a message), or a bubble at the right (the user's message) */
enum { KIT_SKELETON_CODE, KIT_SKELETON_TEXT, KIT_SKELETON_BUBBLE };
void kit_skeleton_box(cui_ctx *ui, const char *id, cui_size width, cui_size height, int shape, float row_h, double since);

/* Winc's check box (12, round 3; the accent and a tick when on, an outline when off) and its label in
 * the small muted text, the whole row clickable; flips *on, true when it did */
bool kit_checkbox(cui_ctx *ui, const char *id, const char *label, bool *on);

/* a small button with a CUI icon (24), the tooltip its name */
bool kit_icon_button(cui_ctx *ui, const char *icon, const char *tip);

/* a card of rows (the composer's @ matches) and its rows: an icon and a label, the arrow keys moving
 * through those of one `group`; true when chosen */
void kit_list_card_begin(cui_ctx *ui);
void kit_list_card_end(cui_ctx *ui);
#define kit_list_card(ui) for (int kit__lc = (kit_list_card_begin(ui), 1); kit__lc; kit__lc = 0, kit_list_card_end(ui))
bool kit_list_item(cui_ctx *ui, const char *label, const char *icon, const char *group);
bool kit_copy_action(cui_ctx *ui, const char *id, const char *text);   /* a reply's copy button; true when it copied */
/* A reply's actions (docs/design/agent/translation.md TR1): copy, the votes, then translate in one of KIT_TR_* (KIT_TR_OFF: no
 * translate button). Returns CUI_RESPONSE_* bits, KIT_REPLY_TRANSLATE when translate was pressed (what it does is the caller's:
 * start, stop, open or close, try again) */
enum { KIT_TR_OFF, KIT_TR_NONE, KIT_TR_RUNNING, KIT_TR_CLOSED, KIT_TR_OPEN, KIT_TR_ERROR };
#define KIT_REPLY_TRANSLATE 0x1000
int kit_reply_actions(cui_ctx *ui, const char *id, const char *copy_text, int tr, const char *tr_tip);
bool kit_copy_button(cui_ctx *ui, const char *id, const char *text);   /* a plain copy button (an icon, a check when copied); true when it copied */
/* a picture to zoom and pan on a checkerboard, filling its box; JSON as a tree that folds */
void kit_image_view(cui_ctx *ui, const char *id, cui_texture tex, int w, int h, cui_image_view *view);
void kit_picture(cui_ctx *ui, cui_texture tex, float w, float h, float radius);   /* a picture drawn at w x h points */
void kit_json_view(cui_ctx *ui, const char *id, const char *text);

/* ---- controls (controls.c) ---- */

/* Winc's switch, 32 x 18 in a hit area a ring larger: the accent and the knob at the right when on,
 * sliding over; true when clicked (the caller flips its value) */
bool kit_switch(cui_ctx *ui, const char *id, bool on);
/* − value +, 92 x 28: the buttons fill only when hovered and dim at the ends; true when it changed *value */
bool kit_stepper(cui_ctx *ui, const char *id, int *value, int min, int max, int step);
/* a segmented control, 28 high: a track, the chosen segment raised (sliding to a new one), all as wide
 * as the widest label; true when it changed *index */
bool kit_segmented(cui_ctx *ui, const char *id, const char *const *labels, int n, int *index);
/* the same, at most `most` wide (0 no limit): past it the segments share the width, their labels clipped */
bool kit_segmented_in(cui_ctx *ui, const char *id, const char *const *labels, int n, int *index, float most);
/* the value chosen, right-aligned, with up-down arrows; a click opens its choices in a menu (ticked);
 * width 0: 150. True when it changed *index */
bool kit_select(cui_ctx *ui, const char *id, const char *const *labels, int n, int *index, float width);
/* A date range's choice, in the select's look: `text` (the range as the caller says it) with up-down arrows; a click
 * opens a popover with the presets at the left (menu rows, a tick on the one `checked`) and one or two months at the
 * right (as the window has room) where a start and an end are clicked, opening on *range. Returns -1 nothing, 0..n-1
 * the preset chosen, n a range picked in the months (*range set: start..end, inclusive). The months' names are the
 * interface language's (kit_cui_strings). */
typedef struct { const char *label; bool checked; } kit_range_preset;
int kit_date_range(cui_ctx *ui, const char *id, const char *text, const char *tip, cui_date_range *range, const kit_range_preset *presets, int n);
/* CUI's own words in the interface language (its calendars' month and weekday names, the Markdown view's "Details",
 * a diff's folded rows): main.c's frame loop calls it every frame; the table is built again when the language changed */
void kit_cui_strings(cui_ctx *ui);
/* A file browser (CUI's cui_file_browser; the places at the side only when given): back, forward and up, the path as
 * segments to click or type, a filter, reload, the entries sorted by their columns, the keys. `list` gives a folder's
 * entries; one whose answer comes later (another machine's, through its core) returns CUI_FILE_LIST_PENDING and is
 * asked every frame until it answers; the list holds what it showed for 150 ms, then skeleton rows (kit_skeleton).
 * *path: the folder shown, the caller's; the browser writes it as the person moves. */
typedef struct kit_file_browser_opts {
    int _;
    float height;                /* 0: 300 */
    bool fill;                   /* as tall as what holds it (a window-level panel's), the list scrolling in it */
    cui_file_list_fn list;
    void *list_user;
    bool hidden;                 /* entries whose name starts with a dot */
    bool folders_only;           /* folders, no Size column (choosing a folder) */
    const char *filter;          /* the files shown: "*.png;*.jpg" (folders always); NULL all */
    int max_entries;             /* 0: CUI's */
    bool dates;                  /* the Date modified column (a lister that gives them) */
    const cui_file_place *places;   /* the sidebar's (another machine's: not this one's); NULL none */
    int place_count;
} kit_file_browser_opts;
cui_file_browser_result kit_file_browser_ex(cui_ctx *ui, const char *id, char *path, size_t cap, const kit_file_browser_opts *o);
#define kit_file_browser(ui, id, path, cap, ...) kit_file_browser_ex((ui), (id), (path), (cap), &(kit_file_browser_opts){ ._ = 0, __VA_ARGS__ })
void kit_date_range_open(cui_ctx *ui, const char *id);   /* opens its popover (a self test) */
const char *kit_month_short(int m);   /* m 0..11: "Jan", "1月" in the interface language */
/* an icon button that can be off (dimmed, no click) */
bool kit_icon_button_on(cui_ctx *ui, const char *icon, const char *tip, bool enabled);
/* the raised segment's fill and edge over a track's color (light: white with a faint edge; dark: a step lighter) */
void kit_segment_colors(uint32_t track, cui_color *raised, cui_color *edge);

/* A modal card of a fixed size over the dimmed window (a settings window): the editor's color, the
 * popup border, radius 12, smaller in a small window (32 kept free around it). Its content fills it
 * and is clipped; closes on Esc and a click outside. */
typedef struct kit_modal_opts { int _; float width, height; } kit_modal_opts;
bool kit_modal_begin_ex(cui_ctx *ui, const char *id, bool *open, const kit_modal_opts *o);
void kit_modal_end(cui_ctx *ui);
#define kit_modal(ui, id, open, ...) for (int kit__o = kit_modal_begin_ex((ui), (id), (open), &(kit_modal_opts){ ._ = 0, __VA_ARGS__ }); kit__o; kit__o = 0, kit_modal_end(ui))

/* A page's section: its title (small, dim; NULL none) over a box in the group color, its rows inside
 * with a separator between them. A setting row: its name at the left with "Reset" after it when
 * `reset` (kit_setting_end returns true when that was clicked), a description under it (the row
 * then 54 high at least, wrapping), and the control the caller builds between begin and end at the
 * right. */
void kit_section_begin(cui_ctx *ui, const char *title);
void kit_section_end(cui_ctx *ui);
#define kit_section(ui, title) for (int kit__s = (kit_section_begin((ui), (title)), 1); kit__s; kit__s = 0, kit_section_end(ui))
/* a section whose title row holds controls at its right: kit_section_head_begin(ui, title), the controls,
 * kit_section_head_end (opens the box), its content, kit_section_end */
void kit_section_head_begin(cui_ctx *ui, const char *title);
void kit_section_head_end(cui_ctx *ui);
#define KIT_SETTING_INSET 14.0f   /* a setting row's side padding (controls.c's INSET): a line of its own under one lines up */
typedef struct kit_setting_opts { int _; const char *description; bool reset; float height; const kit_avatar *avatar; } kit_setting_opts;   /* avatar: before the label (a role's row) */
bool kit_setting_begin_ex(cui_ctx *ui, const char *id, const char *label, const kit_setting_opts *o);
bool kit_setting_end(cui_ctx *ui);
/* inside a section, never a bare kit_text (it would touch the box's edges): a section with no rows says so in
 * kit_setting_empty (a row's height, muted); a sentence about its rows is kit_section_note (padded as a row, dim) */
void kit_setting_empty(cui_ctx *ui, const char *text);
void kit_section_note(cui_ctx *ui, const char *text);

/* a row of a page list (the settings window's left column): a CUI icon (CUI_ICON_*, NULL none) and
 * the name, 32 high; the current page filled, a hovered one lighter; true when clicked */
bool kit_nav_item(cui_ctx *ui, const char *id, const char *label, const char *icon, bool selected);

/* a search field (Winc's settings search, 28 high, filling its row): the magnifier, the text; an
 * accent ring with the keyboard. Returns cui_input's flags; *focused (may be NULL) as last frame */
int kit_search_field(cui_ctx *ui, const char *id, char *buf, size_t cap, const char *placeholder, bool autofocus, bool *focused);
void kit_keycap(cui_ctx *ui, const char *keys);                  /* keys in a chip, 20 high (Winc's keycap) */
void kit_title(cui_ctx *ui, const char *text);                   /* a page's large title: the medium face at 20 */
bool kit_link(cui_ctx *ui, const char *id, const char *text);    /* muted text, a band on hover; true when clicked */
void kit_breadcrumb(cui_ctx *ui, const char *first, const char *second);   /* "first › second", filling its row */
/* a column of `width` at the left of a card, in the group color (a page list) */
void kit_side_panel_begin(cui_ctx *ui, float width);
void kit_side_panel_end(cui_ctx *ui);
#define kit_side_panel(ui, width) for (int kit__sp = (kit_side_panel_begin((ui), (width)), 1); kit__sp; kit__sp = 0, kit_side_panel_end(ui))

/* ---- charts (charts.c) ---- */

/* a series' color: the accent, then the theme's ANSI colors in turn; i < 0: "the rest" (dim) */
yc_color kit_series_color(int i);
/* a figure in a tile: its label, the value large with a small trend beside it (ntrend values, oldest first, 0 none), a
 * line under it (a change, a note) in a KIT_TONE_*; tip (NULL none) while the pointer is on the tile; width 0: as wide
 * as it is given */
void kit_stat_tile(cui_ctx *ui, const char *id, const char *label, const char *value, const char *note, int note_tone, const char *tip,
                   const float *trend, int ntrend, float width);

#define KIT_BARS_MAX 400   /* buckets a bar chart draws; past them not drawn */
typedef struct {
    const int64_t *v;            /* v[bucket * groups + group]; the caller's, kept as long as it is drawn */
    int buckets, groups;
    bool last_other;             /* the last group is "the rest": its dim color */
    const float *line;           /* a rate a bucket (0..1, < 0 none) over the bars, its scale at the right; NULL none */
    float line_lo;               /* the rate's scale runs line_lo..1 (a rate that stays near the top keeps its shape) */
    const char *line_label;      /* its scale, at the top right ("90–100%") */
    const char *x_labels;        /* a bucket's label at x_labels + i * x_label_w (NUL-terminated in it); the caller's, kept as v
                                  * is. As many drawn as fit, evenly spaced */
    int x_label_w;
    const char *y_max;           /* the bars' scale's top */
    int now;                     /* buckets from this one on are still to come: their part shaded (<= 0 or >= buckets none) */
} kit_bars;
/* the bucket (or day) under the pointer, -1 none, its rectangle, and whether it was clicked */
typedef struct { int hovered; cui_rect rect; bool clicked; } kit_chart_hit;
kit_chart_hit kit_bar_chart(cui_ctx *ui, const char *id, const kit_bars *b, float height);

#define KIT_HEAT_MAX 400   /* days a heat map draws */
typedef struct {
    const double *v;             /* a value a day, oldest first; the caller's */
    int n;
    int first_wday;              /* the first day's row: 0 Monday .. 6 Sunday */
    double q[4];                 /* the four thresholds of the five levels (none, and four) */
    int nmonths;
    int month_col[13];           /* each month's label over its first week's column */
    char month[13][16];
} kit_heat;
kit_chart_hit kit_heatmap(cui_ctx *ui, const char *id, const kit_heat *h);

#define KIT_METER_WARN 0.8f   /* a meter at this much or more: the warning's color (as the status bar's LIMIT_WARN) */
void kit_meter(cui_ctx *ui, const char *id, float used, float width);   /* used 0..1, moving to a new value */

#endif
