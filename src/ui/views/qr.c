/* A text as a QR code, for a phone's camera: a remote computer's share code, a channel set up by scanning. Encoded once a
 * text and kept (the one text there is on screen; such a text is a secret or as good as one: the next takes its place),
 * drawn black on white with the standard's quiet zone of 4 modules whatever the theme (a scanner wants contrast), each dark
 * run one rectangle, a module a whole number of pixels. */
#include "ui/ui_internal.h"
#include <string.h>
#include <qrcodegen.h>

static struct { char text[1024]; uint8_t code[qrcodegen_BUFFER_LEN_MAX]; bool ok; } QR;

static bool encode(const char *text) {
    if (!text || !*text || strlen(text) >= sizeof QR.text) return false;
    if (strcmp(QR.text, text)) {
        static uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
        yb_snprintf(QR.text, sizeof QR.text, "%s", text);
        /* (a long one: the least that corrects, so its modules stay large enough; a better level when it costs no size) */
        QR.ok = qrcodegen_encodeText(text, tmp, QR.code, strlen(text) > 200 ? qrcodegen_Ecc_LOW : qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true);
        memset(tmp, 0, sizeof tmp);
    }
    return QR.ok;
}

static void paint(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    if (!QR.ok) return;
    int n = qrcodegen_getSize(QR.code), all = n + 8;
    float m = r.w < r.h ? r.w : r.h, cell = (float)(int)(m / (float)all);
    if (cell < 1) cell = m / (float)all;
    float x0 = r.x + (r.w - cell * (float)all) / 2, y0 = r.y + (r.h - cell * (float)all) / 2;
    cui_draw_rect(ui, (cui_rect){ x0, y0, cell * (float)all, cell * (float)all }, CUI_CORNERS(4), (cui_color){ 255, 255, 255, 255 });
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n;) {
            if (!qrcodegen_getModule(QR.code, x, y)) { x++; continue; }
            int e = x;
            while (e < n && qrcodegen_getModule(QR.code, e, y)) e++;
            cui_draw_rect(ui, (cui_rect){ x0 + cell * (float)(x + 4), y0 + cell * (float)(y + 4), cell * (float)(e - x), cell }, CUI_CORNERS(0), (cui_color){ 0, 0, 0, 255 });
            x = e;
        }
}

int ui_qr_size(const char *text) { return encode(text) ? qrcodegen_getSize(QR.code) + 8 : 0; }

bool ui_qr(cui_ctx *ui, const char *id, const char *text, float side) {
    if (!encode(text)) return false;
    cui_canvas(ui, id, CUI_PX(side), CUI_PX(side), paint, NULL, 0);
    return true;
}
