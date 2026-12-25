/* L2 boxes: look and glyph tables, the shown text and the state's look (RFC-0001 D1, D10). */
#include "box.h"
#include "flow.h"

#define RGB_(r, g, b) ((unsigned)(r) << 16 | (unsigned)(g) << 8 | (unsigned)(b))
/* Built-in palettes (N-C2, N-C6, N-C9), generated into palettes.inc: never edit by hand. */
const slit__look slit__looks[SLIT__P_COUNT][2] = {
#include "palettes.inc"
};

static const wchar_t *const glyphs[2][SLIT__G_COUNT] = {
    { L"\x25A0", L"\x25A1", L"\x25CF", L"\x25CB", L"< ", L" >", L"^", L"v" },
    { L"\x2611", L"\x2610", L"\x25C9", L"\x25CB", L"\x25C0 ", L" \x25B6", L"\x25B2", L"\x25BC" },
};
const wchar_t *slit__glyph(int unicode, int g) {
    if (g < 0 || g >= SLIT__G_COUNT) return L"";
    return glyphs[unicode != 0][g];
}

typedef struct { wchar_t *o; int cap, n; } out;
static void add(out *w, const wchar_t *s, int n) {
    if (!s) return;
    if (n < 0) { n = 0; while (s[n]) n++; }
    for (int k = 0; k < n; k++) { if (w->n < w->cap) w->o[w->n] = s[k]; w->n++; }
}
int slit__bar_fill_px(int val, int lo, int hi, int width, int indet, int *l_out, int *r_out) {
    if (!l_out || !r_out || width <= 0) {
        if (l_out) *l_out = 0;
        if (r_out) *r_out = 0;
        return 0;
    }
    if (indet && hi <= 0) {
        int seg_w = width / 4;
        if (seg_w < 8) seg_w = width < 8 ? width : 8;
        int t = (int)(((unsigned)val + 33u) % 100u);
        int pos = t <= 50 ? t * 2 : (100 - t) * 2;
        int l = ((width - seg_w) * pos) / 100;
        *l_out = l; *r_out = l + seg_w;
        return *r_out > *l_out;
    }
    if (!indet && hi <= lo) { *l_out = 0; *r_out = 0; return 0; }
    int base = (lo < hi) ? lo : 0;
    if (val <= base) { *l_out = 0; *r_out = 0; return 0; }
    if (val >= hi) { *l_out = 0; *r_out = width; return 1; }
    unsigned span = (unsigned)hi - (unsigned)base;
    unsigned pos = (unsigned)val - (unsigned)base;
    unsigned lim = 0x7FFFFFFFu / (unsigned)width;
    while (span > 1u && pos > lim) { span >>= 1; pos >>= 1; }
    int fw = (pos >= span) ? width : (int)((pos * (unsigned)width + span / 2u) / span);
    if (fw < 0) fw = 0;
    if (fw > width) fw = width;
    *l_out = 0; *r_out = fw;
    return fw > 0;
}
int slit__meter_fill_px(int val, int lo, int hi, int width, int *l_out, int *r_out) {
    return slit__bar_fill_px(val, lo, hi, width, 1, l_out, r_out);
}
int slit__bar_value_at(int x, int width, int lo, int hi, int step) {
    if (hi <= lo || x <= 0 || width <= 0) return lo;
    if (width == 1 || x >= width) return hi;
    unsigned span = (unsigned)hi - (unsigned)lo;
    unsigned uw = (unsigned)width, ux = (unsigned)x;
    unsigned q = span / uw, r = span % uw;
    unsigned rx = ux, rw = uw;
    while (rx > 0u && rw > 1u && r > 0x7FFFFFFFu / rx) { rx >>= 1; rw >>= 1; }
    unsigned off = ux * q + (rw > 0u ? (rx * r + rw / 2u) / rw : 0u);
    if (off > span) off = span;
    unsigned s = step > 0 ? (unsigned)step : 1u;
    if (s > 1u && off > 0u && off < span) {
        unsigned sq = off / s, rem = off % s;
        if (rem >= s - s / 2u) off = (sq >= span / s) ? span : (sq + 1u) * s;
        else off = sq * s;
    }
    return (int)((unsigned)lo + off);
}

int slit__box_label(const slit__box *b, int unicode, wchar_t *o, int cap) {
    if (!b || !o || cap < 1) return -1;
    out w = { o, cap - 1, 0 };
    switch (b->behaviour) {
    case SLIT__B_TOGGLE:
        add(&w, slit__glyph(unicode, b->value ? SLIT__G_ON : SLIT__G_OFF), -1);
        if (b->text && b->len > 0) add(&w, L" ", 1);
        break;
    case SLIT__B_PICK:
        if (b->form == SLIT__PICK_RADIO) {
            add(&w, slit__glyph(unicode, b->value ? SLIT__G_RADIO_ON : SLIT__G_RADIO_OFF), -1);
            if (b->text && b->len > 0) add(&w, L" ", 1);
        }
        if (b->form == SLIT__PICK_CHOICE) {
            add(&w, slit__glyph(unicode, SLIT__G_PREV), -1);
            if (b->choices && b->max >= b->min && b->value >= b->min && b->value <= b->max)
                add(&w, b->choices[(unsigned)b->value - (unsigned)b->min], -1);
            add(&w, slit__glyph(unicode, SLIT__G_NEXT), -1);
            goto done;
        }
        break;
    case SLIT__B_EDIT: case SLIT__B_KEYS: {     /* the buffer's first line, or placeholder text when empty */
        if (b->buf && b->cap > 0 && b->buf[0]) {
            int n = 0;
            while (n < b->cap && b->buf[n] && b->buf[n] != L'\r' && b->buf[n] != L'\n') n++;
            if (b->behaviour == SLIT__B_EDIT && (b->flags & SLIT__BF_EDIT_MASKED)) {
                static const wchar_t dot = L'\x2022';
                for (int k = 0; k < n; k++) add(&w, &dot, 1);
            } else if (n > 0) add(&w, b->buf, n);
        } else if (b->text && b->len != 0) {
            add(&w, b->text, b->len);
        }
        goto done;
    }
    }
    if (b->text) add(&w, b->text, b->len);
done:
    if (w.n > w.cap) return -1;
    o[w.n] = 0;
    return w.n;
}

int slit__box_focusable(const slit__box *b) {
    return b->kind == SLIT__BOX && b->behaviour != SLIT__B_NONE && b->behaviour != SLIT__B_METER &&
           b->behaviour != SLIT__B_KEYS && !(b->flags & SLIT__BF_DISABLED);
}

slit__paint slit__box_paint(const slit__box *b, unsigned state, const slit__look *k) {
    slit__paint p = { 0, 0, k->c[SLIT__C_FG], SLIT__FONT_NORMAL };
    int s = b->style & 0x0F;
    if (s == SLIT__S_MUTED) p.fg = k->c[SLIT__C_MUTED];
    if (s == SLIT__S_ERROR) p.fg = k->c[SLIT__C_DANGER];
    if (s == SLIT__S_KEY) p.font = SLIT__FONT_KEY;
    if (s == SLIT__S_SUCCESS) p.fg = k->c[SLIT__C_SUCCESS];
    if (s == SLIT__S_WARN) p.fg = k->c[SLIT__C_WARN];
    if (s == SLIT__S_HEADING || (b->style & SLIT__S_BOLD)) p.font = SLIT__FONT_BOLD;
    if (b->behaviour == SLIT__B_PRESS) {
        p.has_fill = 1; p.fill = k->c[SLIT__C_BG3];
        if (b->flags & SLIT__BF_DEFAULT) { p.fill = k->c[SLIT__C_ACCENT]; p.fg = k->c[SLIT__C_ON_ACCENT]; }
    }
    if (b->behaviour == SLIT__B_EDIT || b->behaviour == SLIT__B_KEYS) {
        p.has_fill = 1; p.fill = k->c[SLIT__C_BG2];
        if (!(b->buf && b->cap > 0 && b->buf[0]) && b->text && b->len != 0 && !(b->flags & SLIT__BF_DISABLED))
            p.fg = k->c[SLIT__C_MUTED];
    }
    if (b->behaviour == SLIT__B_CAPTURE) {
        p.has_fill = 1; p.fill = k->c[SLIT__C_BG2]; p.font = SLIT__FONT_KEY;
    }
    if (b->behaviour == SLIT__B_METER || b->behaviour == SLIT__B_RANGE) { p.has_fill = 1; p.fill = k->c[SLIT__C_BG2]; }
    if (b->behaviour == SLIT__B_PICK && b->form == SLIT__PICK_CHOICE) { p.has_fill = 1; p.fill = k->c[SLIT__C_BG2]; }
    if (b->behaviour == SLIT__B_PICK && b->form == SLIT__PICK_TAB && b->value) {
        p.has_fill = 1; p.fill = k->c[SLIT__C_SELECT]; p.font = SLIT__FONT_BOLD;
    }
    if ((state & SLIT__ST_HOVER) && !(state & SLIT__ST_PRESSED) && !(b->flags & (SLIT__BF_DISABLED | SLIT__BF_RGB))) {
        if (!p.has_fill) { p.has_fill = 1; p.fill = k->c[SLIT__C_BG2]; }
        else if (b->behaviour == SLIT__B_EDIT || b->behaviour == SLIT__B_CAPTURE ||
                 b->behaviour == SLIT__B_RANGE ||
                 (b->behaviour == SLIT__B_PICK && b->form == SLIT__PICK_CHOICE))
            p.fill = k->c[SLIT__C_BG3];
        else if (b->behaviour == SLIT__B_PRESS && !(b->flags & SLIT__BF_DEFAULT)) p.fill = k->c[SLIT__C_SELECT];
    }
    int one = k->c[SLIT__C_SELECT] == k->c[SLIT__C_ACCENT];   /* high contrast: one highlight colour */
    if ((state & SLIT__ST_PRESSED) && !(one && b->behaviour == SLIT__B_RANGE)) {
        p.has_fill = 1; p.fill = k->c[SLIT__C_SELECT]; p.fg = k->c[SLIT__C_FG];
    }
    if (one && p.has_fill && p.fill == k->c[SLIT__C_ACCENT]) p.fg = k->c[SLIT__C_ON_ACCENT];
    if (b->flags & SLIT__BF_RGB) { p.has_fill = 1; p.fill = b->rgb; p.fg = slit__text_on(b->rgb); }
    if (b->flags & SLIT__BF_DISABLED) {          /* never the accent: it would hide the text */
        if (b->behaviour == SLIT__B_PRESS) p.fill = k->c[SLIT__C_BG3];
        p.fg = k->c[SLIT__C_LINE];
    }
    return p;
}
