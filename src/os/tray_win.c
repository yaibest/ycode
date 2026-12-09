/* os/tray.h on Windows (L6, docs/design/product/tray-resident.md): a notification-area icon (Shell_NotifyIconW,
 * NOTIFYICON_VERSION_4) on a message-only window; its menu a popup menu built again from the rows given each time it
 * opens (a row's detail after a tab: Windows puts it at the right, where shortcuts go). The dot and the warning mark
 * are drawn into the icon's pixels. Wakes are posted messages; the icon comes back when Explorer restarts
 * (TaskbarCreated). The main thread only, but yc_tray_wake and yc_tray_stop (PostMessageW, any thread). */
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include "os/tray.h"
#include "os/win32.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

#define WM_TRAY_ICON (WM_APP + 1)
#define WM_TRAY_WAKE (WM_APP + 2)
#define WM_TRAY_STOP (WM_APP + 3)
#define TRAY_ROWS 64   /* rows kept for the menu; past it the rest are not shown */
#define TRAY_PX 36     /* the icon's pixels (tray.c gives 36 x 36) */

static HWND win;
static UINT taskbar_created;
static void (*on_click)(int id);
static void (*on_wake)(void);
static unsigned char base_px[TRAY_PX * TRAY_PX * 4];
static int px_w, px_h, cur_state;
static HICON icon;
static struct { char *label, *detail; int id; bool checked, disabled, separator, child; } rows[TRAY_ROWS];
static int nrows;

/* RGBA (straight alpha) to an icon: a 32-bit top-down DIB for its colors, an empty mask (the alpha is the shape) */
static HICON make_icon(const unsigned char *rgba, int w, int h) {
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof bi);
    bi.bV5Size = sizeof bi;
    bi.bV5Width = w;
    bi.bV5Height = -h;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void *bits = NULL;
    HDC dc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    if (!color || !bits) return NULL;
    unsigned char *o = bits;
    for (int i = 0; i < w * h; i++) {   /* RGBA to BGRA */
        o[i * 4 + 0] = rgba[i * 4 + 2];
        o[i * 4 + 1] = rgba[i * 4 + 1];
        o[i * 4 + 2] = rgba[i * 4 + 0];
        o[i * 4 + 3] = rgba[i * 4 + 3];
    }
    HBITMAP mask = CreateBitmap(w, h, 1, 1, NULL);
    ICONINFO ii = { TRUE, 0, 0, mask, color };
    HICON ic = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return ic;
}

/* the icon with its mark at the bottom right: a dot (red) or a triangle (amber), a dark rim so it shows on any taskbar */
static HICON icon_for(int state) {
    static unsigned char px[TRAY_PX * TRAY_PX * 4];
    memcpy(px, base_px, (size_t)px_w * (size_t)px_h * 4);
    if (state != YC_TRAY_PLAIN) {
        int r = px_w / 4, cx = px_w - r - 1, cy = px_h - r - 1;
        for (int y = cy - r - 1; y <= cy + r + 1; y++)
            for (int x = cx - r - 1; x <= cx + r + 1; x++) {
                if (x < 0 || y < 0 || x >= px_w || y >= px_h) continue;
                int dx = x - cx, dy = y - cy;
                bool in, rim;
                if (state == YC_TRAY_DOT) { int d = dx * dx + dy * dy; in = d <= r * r; rim = !in && d <= (r + 1) * (r + 1); }
                else {   /* a triangle pointing up: |dx| grows with the row */
                    int row = dy + r;   /* 0 at its tip */
                    in = row >= 0 && row <= 2 * r && 2 * abs(dx) <= row;
                    rim = !in && row >= -1 && row <= 2 * r + 1 && 2 * abs(dx) <= row + 2;
                }
                if (!in && !rim) continue;
                unsigned char *p = px + ((size_t)y * (size_t)px_w + (size_t)x) * 4;
                if (rim) { p[0] = 32; p[1] = 32; p[2] = 32; }
                else if (state == YC_TRAY_DOT) { p[0] = 230; p[1] = 60; p[2] = 50; }
                else { p[0] = 240; p[1] = 170; p[2] = 30; }
                p[3] = 255;
            }
    }
    return make_icon(px, px_w, px_h);
}

static bool icon_shown = true;   /* the setting "show in the menu bar": off, no icon (the process stays) */

static void icon_add(void) {
    NOTIFYICONDATAW nd;
    memset(&nd, 0, sizeof nd);
    nd.cbSize = sizeof nd;
    nd.hWnd = win;
    nd.uID = 1;
    nd.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nd.uCallbackMessage = WM_TRAY_ICON;
    nd.hIcon = icon;
    wcscpy_s(nd.szTip, sizeof nd.szTip / sizeof nd.szTip[0], L"YCode");
    Shell_NotifyIconW(NIM_ADD, &nd);
    nd.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nd);
}

static void menu_show(int x, int y) {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    for (int i = 0; i < nrows; i++) {
        if (rows[i].separator) { AppendMenuW(m, MF_SEPARATOR, 0, NULL); continue; }
        char *text = yc_printf("%s%s%s%s", rows[i].child ? "    " : "", rows[i].label ? rows[i].label : "", rows[i].detail ? "\t" : "",
                               rows[i].detail ? rows[i].detail : "");
        for (char *c = text; *c; c++) if (*c == '&') *c = '+';   /* (& would underline the next letter) */
        wchar_t *w = yc_wide(text);
        UINT flags = MF_STRING | (rows[i].checked ? MF_CHECKED : 0) | (!rows[i].id || rows[i].disabled ? MF_GRAYED : 0);
        AppendMenuW(m, flags, (UINT_PTR)rows[i].id, w ? w : L"");   /* the row's own id: the rows may be rebuilt while the menu is up (its loop dispatches the wake) */
        free(w);
        free(text);
    }
    SetForegroundWindow(win);   /* (else the menu does not close when clicked elsewhere) */
    int got = (int)TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN, x, y, win, NULL);
    PostMessageW(win, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (got > 0 && on_click) on_click(got);
}

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TRAY_ICON) {
        UINT ev = LOWORD(lp);
        if (ev == WM_CONTEXTMENU || ev == NIN_SELECT || ev == NIN_KEYSELECT) menu_show((short)LOWORD(wp), (short)HIWORD(wp));
        return 0;
    }
    if (msg == WM_TRAY_WAKE) { if (on_wake) on_wake(); return 0; }
    if (msg == WM_TRAY_STOP) { PostQuitMessage(0); return 0; }
    if (taskbar_created && msg == taskbar_created) { if (icon_shown) icon_add(); return 0; }   /* Explorer started again */
    return DefWindowProcW(h, msg, wp, lp);
}

bool yc_tray_init(const unsigned char *rgba, int w, int h, bool template_image, void (*clicked)(int id)) {
    (void)template_image;   /* (no template images here: tray.c gives the colored one) */
    if (w <= 0 || h <= 0 || w > TRAY_PX || h > TRAY_PX) return false;
    on_click = clicked;
    memcpy(base_px, rgba, (size_t)w * (size_t)h * 4);
    px_w = w;
    px_h = h;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ycode-tray";
    if (!RegisterClassExW(&wc)) return false;
    /* a hidden top-level window (a message-only one gets no TaskbarCreated: that is broadcast to top-level windows) */
    win = CreateWindowExW(WS_EX_TOOLWINDOW, L"ycode-tray", L"ycode", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    if (!win) return false;
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    icon = icon_for(YC_TRAY_PLAIN);
    if (!icon) return false;
    icon_add();
    return true;
}

void yc_tray_state(int state) {
    if (!win || state == cur_state) return;
    cur_state = state;
    HICON next = icon_for(state);
    if (!next) return;
    NOTIFYICONDATAW nd;
    memset(&nd, 0, sizeof nd);
    nd.cbSize = sizeof nd;
    nd.hWnd = win;
    nd.uID = 1;
    nd.uFlags = NIF_ICON;
    nd.hIcon = next;
    Shell_NotifyIconW(NIM_MODIFY, &nd);
    if (icon) DestroyIcon(icon);
    icon = next;
}

void yc_tray_show(bool shown) {
    if (!win || shown == icon_shown) return;
    icon_shown = shown;
    if (shown) { icon_add(); return; }
    NOTIFYICONDATAW nd;
    memset(&nd, 0, sizeof nd);
    nd.cbSize = sizeof nd;
    nd.hWnd = win;
    nd.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nd);
}

bool yc_tray_available(void) { return true; }
void yc_tray_on_reopen(void (*reopened)(void)) { (void)reopened; }   /* opening the app starts a window of its own here */

void yc_tray_menu(const yc_tray_item *items, int n) {
    for (int i = 0; i < nrows; i++) { free(rows[i].label); free(rows[i].detail); }
    nrows = 0;
    for (int i = 0; i < n && nrows < TRAY_ROWS; i++) {
        rows[nrows].label = items[i].label ? yc_strdup(items[i].label) : NULL;
        rows[nrows].detail = items[i].detail ? yc_strdup(items[i].detail) : NULL;
        rows[nrows].id = items[i].id;
        rows[nrows].checked = items[i].checked;
        rows[nrows].disabled = items[i].disabled;
        rows[nrows].separator = items[i].separator;
        rows[nrows].child = items[i].child;
        nrows++;
    }
}

void yc_tray_run(void (*woken)(void)) {
    on_wake = woken;
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    NOTIFYICONDATAW nd;
    memset(&nd, 0, sizeof nd);
    nd.cbSize = sizeof nd;
    nd.hWnd = win;
    nd.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nd);
}

/* busy: EcoQoS (execution speed throttling) off for this process; idle: the system decides again */
void yc_tray_busy(bool busy) {
    static int was = -1;
    if (was == (int)busy) return;
    was = busy;
    PROCESS_POWER_THROTTLING_STATE st;
    memset(&st, 0, sizeof st);
    st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    st.ControlMask = busy ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    st.StateMask = 0;   /* (with the bit in ControlMask: never throttled; ControlMask 0: the system's own policy) */
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof st);   /* (fails before Windows 10 1709: nothing to do) */
}

void yc_tray_wake(void) { if (win) PostMessageW(win, WM_TRAY_WAKE, 0, 0); }
void yc_tray_stop(void) { if (win) PostMessageW(win, WM_TRAY_STOP, 0, 0); }

/* MessageBoxW: its buttons are the system's own OK and Cancel (in the system's language), not ok and cancel */
bool yc_tray_confirm(const char *title, const char *text, const char *ok, const char *cancel) {
    (void)ok; (void)cancel;
    wchar_t *wt = yc_wide(title ? title : ""), *wx = yc_wide(text ? text : "");
    int r = MessageBoxW(win, wx, wt, MB_OKCANCEL | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST);
    free(wt);
    free(wx);
    return r == IDOK;
}
#endif
