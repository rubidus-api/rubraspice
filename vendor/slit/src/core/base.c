/* L0 base (RFC-0001 section 6, D11, D13). Platform-free; no C runtime. */
#include "base.h"

#define SLIT__INT_MAX 0x7FFFFFFF
#define SLIT__INT_MIN (-0x7FFFFFFF - 1)

static int floordiv(int n, int d) {   /* d > 0; C division truncates toward zero */
    int q = n / d;
    return (n % d != 0 && n < 0) ? q - 1 : q;
}
static int clamp_int(long long v) {
    return v > SLIT__INT_MAX ? SLIT__INT_MAX : v < SLIT__INT_MIN ? SLIT__INT_MIN : (int)v;
}

int slit__px(int dip, int dpi) {
    if (dpi <= 0) return dip;
    if (dpi > 9600) dpi = 9600;
    int q = dip / 96, r = dip % 96;
    return clamp_int((long long)q * dpi + floordiv(r * dpi + 48, 96));
}
int slit__dip(int px, int dpi) {
    if (dpi <= 0) return px;
    if (dpi > 9600) dpi = 9600;
    int q = px / dpi, r = px % dpi;
    return clamp_int((long long)q * 96 + floordiv(r * 96 + dpi / 2, dpi));
}
unsigned slit__scale_u32(unsigned a, unsigned b, unsigned d, int round) {
    if (d == 0) return 0;
    if (a > d) a = d;
    unsigned long long num = (unsigned long long)a * b + (round ? (unsigned long long)(d / 2u) : 0ull);
    unsigned long long rem = num >> 32;
    unsigned lo = (unsigned)num, q = 0;
    for (int i = 0; i < 32; i++) {
        rem = (rem << 1) | (lo >> 31);
        lo <<= 1; q <<= 1;
        if (rem >= d) { rem -= d; q |= 1u; }
    }
    return q;
}
int slit__align_up(int v, int u) {
    if (u <= 0 || v <= 0) return v;
    unsigned r = (unsigned)v % (unsigned)u;
    if (r == 0) return v;
    unsigned add = (unsigned)u - r;
    return (unsigned)v > (unsigned)SLIT__INT_MAX - add ? SLIT__INT_MAX : (int)((unsigned)v + add);
}

slit__rect slit__rect_px(slit__rect d, int dpi) {
    return (slit__rect){ slit__px(d.l, dpi), slit__px(d.t, dpi), slit__px(d.r, dpi), slit__px(d.b, dpi) };
}
int slit__border_px(int w, int dpi) {
    if (w <= 0) return 0;
    int p = slit__px(w, dpi);
    return p < 1 ? 1 : p;
}
slit__rect slit__inset(slit__rect r, int by) { return (slit__rect){ r.l + by, r.t + by, r.r - by, r.b - by }; }
int slit__rect_has(slit__rect r, int x, int y) { return x >= r.l && x < r.r && y >= r.t && y < r.b; }

slit__rect slit__place_popup(slit__rect anchor, int w, int h, slit__rect work) {
    int x = anchor.l, y = anchor.b;
    if (y + h > work.b) {
        if (anchor.t - h >= work.t) y = anchor.t - h;
        else y = (anchor.t - work.t) > (work.b - anchor.b) ? work.t : work.b - h;
    }
    if (y + h > work.b) y = work.b - h;
    if (y < work.t) y = work.t;
    if (x + w > work.r) x = work.r - w;
    if (x < work.l) x = work.l;
    return (slit__rect){ x, y, x + w, y + h };
}

/* ---- the arena ---- */
void slit__arena_init(slit__arena *a, void *mem, size_t cap) { a->mem = mem; a->cap = cap; a->lo = 0; a->hi = cap; }
void slit__arena_reset(slit__arena *a) { a->lo = 0; a->hi = a->cap; }
size_t slit__arena_used(const slit__arena *a) { return a->lo + (a->cap - a->hi); }
void *slit__arena_items(slit__arena *a, size_t n) {
    if (!a || !a->mem || a->lo > a->hi) return NULL;
    size_t rem = a->hi - a->lo, pad = (8u - (a->lo & 7u)) & 7u;
    if (pad > rem || n > rem - pad) return NULL;
    size_t at = a->lo + pad;
    a->lo = at + n;
    return a->mem + at;
}
wchar_t *slit__arena_text(slit__arena *a, const wchar_t *s, int n) {
    if (!a || !a->mem || n < 0 || (n > 0 && !s) || a->lo > a->hi) return NULL;
    size_t max_n = (~(size_t)0) / sizeof(wchar_t) - 1;
    if ((size_t)n > max_n) return NULL;
    size_t bytes = ((size_t)n + 1) * sizeof(wchar_t);
    if (bytes > a->hi) return NULL;
    size_t at = (a->hi - bytes) & ~(sizeof(wchar_t) - 1);
    size_t pad = (sizeof(wchar_t) - (a->lo & (sizeof(wchar_t) - 1))) & (sizeof(wchar_t) - 1);
    if (pad > a->hi - a->lo || at < a->lo + pad) return NULL;
    wchar_t *t = (wchar_t *)(void *)(a->mem + at);
    for (int i = 0; i < n; i++) t[i] = s[i];
    t[n] = 0;
    a->hi = at;
    return t;
}

/* ---- UTF-16 <-> UTF-8 ---- */
int slit__utf8_from16(char *dst, int cap, const wchar_t *s, int n) {
    if (!dst || cap <= 0 || n < 0 || (n > 0 && !s)) return -1;
    int k = 0;
    for (int i = 0; i < n; i++) {
        unsigned c = (unsigned short)s[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n && (unsigned short)s[i + 1] >= 0xDC00 && (unsigned short)s[i + 1] <= 0xDFFF)
            c = 0x10000 + ((c - 0xD800) << 10) + ((unsigned short)s[++i] - 0xDC00);
        else if (c >= 0xD800 && c <= 0xDFFF) c = 0xFFFD;
        int len = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (k + len >= cap) return -1;
        if (len == 1) dst[k++] = (char)c;
        else {
            static const unsigned char lead[] = { 0, 0, 0xC0, 0xE0, 0xF0 };
            for (int j = len - 1; j > 0; j--) { dst[k + j] = (char)(0x80 | (c & 0x3F)); c >>= 6; }
            dst[k] = (char)(lead[len] | c); k += len;
        }
    }
    if (k >= cap) return -1;
    dst[k] = 0;
    return k;
}

int slit__utf16_from8(wchar_t *dst, int cap, const char *src, int n) {
    if (!dst || cap <= 0 || n < 0 || (n > 0 && !src)) return -1;
    const unsigned char *s = (const unsigned char *)src; int k = 0;
    for (int i = 0; i < n;) {
        unsigned c = s[i], need = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 4;
        unsigned v = need == 0 ? c : need == 1 ? c & 0x1F : need == 2 ? c & 0x0F : c & 0x07;
        int ok = need < 4 && i + (int)need < n;
        for (unsigned j = 1; ok && j <= need; j++) { if ((s[i + j] & 0xC0) != 0x80) ok = 0; else v = (v << 6) | (s[i + j] & 0x3F); }
        static const unsigned min[] = { 0, 0x80, 0x800, 0x10000 };
        if (ok && (v < min[need] || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))) ok = 0;
        if (!ok) { v = 0xFFFD; i += 1; } else i += (int)need + 1;
        if (k + (v >= 0x10000 ? 2 : 1) >= cap) return -1;
        if (v >= 0x10000) { v -= 0x10000; dst[k++] = (wchar_t)(0xD800 + (v >> 10)); dst[k++] = (wchar_t)(0xDC00 + (v & 0x3FF)); }
        else dst[k++] = (wchar_t)v;
    }
    if (k >= cap) return -1;
    dst[k] = 0;
    return k;
}

/* ---- contrast (RFC-0001 D10: 4.5:1 for text, 3:1 for cues) ---- */
static const unsigned short lin[256] = {   /* sRGB to linear, x 65535 (WCAG 2) */
    0, 20, 40, 60, 80, 99, 119, 139, 159, 179, 199, 219, 241, 264, 288, 313,
    340, 367, 396, 427, 458, 491, 526, 562, 599, 637, 677, 718, 761, 805, 851, 898,
    947, 997, 1048, 1101, 1156, 1212, 1270, 1330, 1391, 1453, 1517, 1583, 1651, 1720, 1790, 1863,
    1937, 2013, 2090, 2170, 2250, 2333, 2418, 2504, 2592, 2681, 2773, 2866, 2961, 3058, 3157, 3258,
    3360, 3464, 3570, 3678, 3788, 3900, 4014, 4129, 4247, 4366, 4488, 4611, 4736, 4864, 4993, 5124,
    5257, 5392, 5530, 5669, 5810, 5953, 6099, 6246, 6395, 6547, 6700, 6856, 7014, 7174, 7335, 7500,
    7666, 7834, 8004, 8177, 8352, 8528, 8708, 8889, 9072, 9258, 9445, 9635, 9828, 10022, 10219, 10417,
    10619, 10822, 11028, 11235, 11446, 11658, 11873, 12090, 12309, 12530, 12754, 12980, 13209, 13440, 13673, 13909,
    14146, 14387, 14629, 14874, 15122, 15371, 15623, 15878, 16135, 16394, 16656, 16920, 17187, 17456, 17727, 18001,
    18277, 18556, 18837, 19121, 19407, 19696, 19987, 20281, 20577, 20876, 21177, 21481, 21787, 22096, 22407, 22721,
    23038, 23357, 23678, 24002, 24329, 24658, 24990, 25325, 25662, 26001, 26344, 26688, 27036, 27386, 27739, 28094,
    28452, 28813, 29176, 29542, 29911, 30282, 30656, 31033, 31412, 31794, 32179, 32567, 32957, 33350, 33745, 34143,
    34544, 34948, 35355, 35764, 36176, 36591, 37008, 37429, 37852, 38278, 38706, 39138, 39572, 40009, 40449, 40891,
    41337, 41785, 42236, 42690, 43147, 43606, 44069, 44534, 45002, 45473, 45947, 46423, 46903, 47385, 47871, 48359,
    48850, 49344, 49841, 50341, 50844, 51349, 51858, 52369, 52884, 53401, 53921, 54445, 54971, 55500, 56032, 56567,
    57105, 57646, 58190, 58737, 59287, 59840, 60396, 60955, 61517, 62082, 62650, 63221, 63795, 64372, 64952, 65535 };

/* Relative luminance of 0xRRGGBB, scaled so 1.0 is 655,350,000 (fits 32 bits, no 64-bit divide). */
static unsigned luma_raw(unsigned rgb) {
    return 2126u * lin[(rgb >> 16) & 255] + 7152u * lin[(rgb >> 8) & 255] + 722u * lin[rgb & 255];
}
int slit__luma(unsigned rgb) { return (int)((luma_raw(rgb) + 32767u) / 65535u); }   /* x 10000 */
/* The contrast ratio x 100 of two colours, larger over smaller: 100 (1:1) to 2100 (21:1). */
int slit__contrast100(unsigned a, unsigned b) {
    unsigned la = luma_raw(a), lb = luma_raw(b);
    if (la < lb) { unsigned t = la; la = lb; lb = t; }
    la = (la + 32767500u) >> 10; lb = (lb + 32767500u) >> 10;   /* + 0.05, then room for x 100 */
    return (int)(la * 100u / lb);
}
/* Black or white text on an explicit fill (a swatch), whichever has more contrast. */
unsigned slit__text_on(unsigned fill) {
    return slit__contrast100(fill, 0x000000) >= slit__contrast100(fill, 0xFFFFFF) ? 0x000000u : 0xFFFFFFu;
}
