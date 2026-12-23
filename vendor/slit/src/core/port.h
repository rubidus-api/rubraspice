/* L1 interface (RFC-0001 section 6): what the platform-free model needs from a platform.
 * Four draw calls (fill, text, image, clip; no lines, D0), text measuring, a clock and a one-shot
 * timer. Coordinates here are device pixels: L2 converts DIPs once (L0) before calling.
 * The edit area's three calls show, read and remove the one native box (RFC-0002). */
#ifndef SLIT_GUI_PORT_H
#define SLIT_GUI_PORT_H
#include "base.h"

enum { SLIT__FONT_NORMAL, SLIT__FONT_BOLD, SLIT__FONT_KEY, SLIT__FONT_COUNT };   /* key: fixed pitch */
enum { SLIT__TEXT_HIDEPREFIX = 1, SLIT__TEXT_SHOWPREFIX = 2, SLIT__TEXT_ELLIPSIS = 4, SLIT__TEXT_CENTER = 8,
       SLIT__TEXT_RIGHT = 16 };   /* D5, U13 */
enum { SLIT__EDIT_MULTILINE = 1, SLIT__EDIT_NOWRAP = 2, SLIT__EDIT_MASKED = 4 };

typedef struct slit__port slit__port;
struct slit__port {
    void *ctx;
    void (*fill)(void *ctx, slit__rect r, unsigned rgb);
    void (*text)(void *ctx, slit__rect r, const wchar_t *s, int n, int font, unsigned rgb, unsigned flags);
    void (*image)(void *ctx, slit__rect r, const void *picture);   /* a module's; NULL in the core */
    void (*clip)(void *ctx, const slit__rect *r);                   /* NULL: no clip */
    /* Width in pixels of s[0..n) and the line height of the font. */
    int (*measure)(void *ctx, const wchar_t *s, int n, int font, int *line_height);
    /* How many units of s[0..n) fit in max_px (never splitting a surrogate pair, U1). */
    int (*fit)(void *ctx, const wchar_t *s, int n, int font, int max_px);
    unsigned (*clock_ms)(void *ctx);
    void (*timer)(void *ctx, int id, unsigned ms);                  /* ms 0: cancel */
    /* The edit area: show the native box at r with the text and focus it; with s 0, only move
     * it (the text typed so far stays). Read its text (returns the length, at most cap - 1,
     * 0-terminated). Remove it. */
    void (*edit_open)(void *ctx, slit__rect r, const wchar_t *s, int n, unsigned flags);
    int (*edit_text)(void *ctx, wchar_t *buf, int cap);
    void (*edit_close)(void *ctx);
};

#endif
