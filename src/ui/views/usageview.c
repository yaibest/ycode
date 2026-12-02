/* The settings' Usage page (F11): each Claude or Codex agent's (and profile's) usage limits as it last said them
 * (RK_AGENTOPTS "limits:<agent>", the same the status bar shows): a row a window, its name, when it resets, a bar
 * with the percent used (the warning's color from LIMIT_WARN). One that has said none yet (no session's reply since,
 * or an API key: those have no windows) says so. ACP agents report no limits: not listed. */
#include "ui/ui_internal.h"
#include "ui/res.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define USAGE_WARN 80      /* as the status bar's LIMIT_WARN */
#define USAGE_WINDOWS 8    /* a driver gives at most 8 (drv_claude.c); past them not shown */
#define USAGE_BAR_W 160.0f

typedef struct { float used; bool warn; } usage_bar;

static void paint_bar(cui_ctx *ui, cui_rect r, void *user) {   /* a 6 high track, the used part filled */
    const usage_bar *b = user;
    const yc_palette *p = ui_pal();
    cui_rect track = { r.x, r.y + r.h / 2 - 3, r.w, 6 };
    cui_draw_rect(ui, track, CUI_CORNERS(3), ui_c(p->border));
    float w = r.w * (b->used < 0 ? 0 : b->used > 1 ? 1 : b->used);
    if (w > 0) cui_draw_rect(ui, (cui_rect){ track.x, track.y, w < 6 ? 6 : w, 6 }, CUI_CORNERS(3), ui_c(b->warn ? p->warning : p->accent));
}

static void window_name(const char *name, char *out, size_t cap) {
    if (!strcmp(name, "5h")) snprintf(out, cap, "%s", TR(usage_window_5h));
    else if (!strcmp(name, "week")) snprintf(out, cap, "%s", TR(usage_window_week));
    else TRF(out, cap, usage_window_other, TS("name", name));
}

static void reset_text(long long resets, char *out, size_t cap) {   /* "Resets in 2 h 13 min (14:30)"; past or unknown: "" */
    time_t now = time(NULL);
    out[0] = 0;
    if (resets <= (long long)now) return;
    long long left = resets - (long long)now;
    time_t at = (time_t)resets;
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &at);
#else
    localtime_r(&at, &tm);
#endif
    char clock[32];
    if (left < 86400) strftime(clock, sizeof clock, "%H:%M", &tm);
    else strftime(clock, sizeof clock, "%m-%d %H:%M", &tm);
    if (left >= 86400) TRF(out, cap, usage_resets_days, TN("d", (int)(left / 86400)), TN("h", (int)(left % 86400 / 3600)), TS("at", clock));
    else if (left >= 3600) TRF(out, cap, usage_resets_hours, TN("h", (int)(left / 3600)), TN("m", (int)(left % 3600 / 60)), TS("at", clock));
    else TRF(out, cap, usage_resets_minutes, TN("m", (int)((left + 59) / 60)), TS("at", clock));
}

static int shown_agents, shown_windows;   /* self test */
void ui_usage_test(int *agents, int *windows) { *agents = shown_agents; *windows = shown_windows; }

void ui_usage_page(cui_ctx *ui) {
    shown_agents = shown_windows = 0;
    kit_text(ui, TR(usage_about), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    for (int a = 0; a < M.nagents; a++) {
        const ui_agent *ag = &M.agents[a];
        if (!ag->driver || (strcmp(ag->driver, "claude") && strcmp(ag->driver, "codex")) || ag->disabled || !ag->available) continue;   /* (not installed: not listed) */
        char key[96];
        snprintf(key, sizeof key, "limits:%s", ag->id);
        const ui_res *r = ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, key }, YC_PRIO_VISIBLE);
        shown_agents++;
        cui_push_id_int(ui, a);
        kit_section_begin(ui, ag->name ? ag->name : ag->id);
        yyjson_doc *d = r && r->state == RS_READY && r->blob && r->n ? yyjson_read(r->blob, r->n, 0) : NULL;
        size_t i, n;
        yyjson_val *w;
        int rows = 0;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, w) {
            const char *name = yyjson_get_str(yyjson_obj_get(w, "name"));
            if (!name || rows >= USAGE_WINDOWS) continue;
            int used = (int)yyjson_get_int(yyjson_obj_get(w, "used"));
            char title[64], desc[96], pct[16];
            window_name(name, title, sizeof title);
            reset_text((long long)yyjson_get_sint(yyjson_obj_get(w, "resets")), desc, sizeof desc);
            snprintf(pct, sizeof pct, "%d%%", used);
            cui_push_id_int(ui, rows);
            kit_setting_begin_ex(ui, "window", title, &(kit_setting_opts){ .description = desc[0] ? desc : NULL });
            cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
                usage_bar b = { (float)used / 100.0f, used >= USAGE_WARN };
                ui_painted(ui, "bar", CUI_PX(USAGE_BAR_W), CUI_PX(16), paint_bar, &b, sizeof b);
                kit_text(ui, pct, .small = true, .mono = true, .nowrap = true, .tone = used >= USAGE_WARN ? KIT_TONE_WARNING : KIT_TONE_TEXT);
            }
            kit_setting_end(ui);
            cui_pop_id(ui);
            rows++;
        }
        yyjson_doc_free(d);
        shown_windows += rows;
        if (!rows) kit_text(ui, TR(usage_none_yet), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        kit_section_end(ui);
        cui_pop_id(ui);
    }
    if (!shown_agents) kit_text(ui, TR(usage_no_agents), .tone = KIT_TONE_DIM, .fill = true);
}
