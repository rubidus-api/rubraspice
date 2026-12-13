/* L0 base (RFC-0001 section 6): no platform, no C runtime beyond memset, memcpy and memmove.
 * Internal to SlitGUI: the prefix slit__ is never part of the public API. */
#ifndef SLIT_GUI_BASE_H
#define SLIT_GUI_BASE_H
#include <stddef.h>
#include <wchar.h>

/* D11: DIPs, 1/96 inch. The one conversion: floor((dip * dpi + 48) / 96), the same on both
 * sides of zero, clamped to signed int range on extreme inputs. */
int slit__px(int dip, int dpi);
/* Pixels back to DIPs, rounded the same way (events): floor((px * 96 + dpi / 2) / dpi). */
int slit__dip(int px, int dpi);
/* Overflow-safe 32-bit scaling without 64-bit division: floor((a * b + (round ? d/2 : 0)) / d) for a <= d, d > 0. */
unsigned slit__scale_u32(unsigned a, unsigned b, unsigned d, int round);
/* Overflow-safe ceiling alignment of positive v to positive unit u. */
int slit__align_up(int v, int u);

typedef struct { int l, t, r, b; } slit__rect;
/* A rectangle converts its edges, so touching boxes touch at every scale (U18). */
slit__rect slit__rect_px(slit__rect dip, int dpi);
/* A border's width converts as a width: max(1, px(width)), 0 for none (U18 rule W). */
int slit__border_px(int width_dip, int dpi);
slit__rect slit__inset(slit__rect r, int by);
int slit__rect_has(slit__rect r, int x, int y);
/* D8: place a popup of size (w, h) below anchor, flipped above or clamped inside work (screen px). */
slit__rect slit__place_popup(slit__rect anchor, int w, int h, slit__rect work);

/* D13: one fixed arena per window. Items grow up from the start (8-aligned), text grows down
 * from the end. A request that does not fit returns NULL and takes nothing. */
typedef struct { unsigned char *mem; size_t cap, lo, hi; } slit__arena;
void slit__arena_init(slit__arena *a, void *mem, size_t cap);
void *slit__arena_items(slit__arena *a, size_t bytes);
wchar_t *slit__arena_text(slit__arena *a, const wchar_t *s, int n);   /* copies n, adds a 0 */
size_t slit__arena_used(const slit__arena *a);
void slit__arena_reset(slit__arena *a);

/* UTF-16 <-> UTF-8 for the values file (D2). A lone surrogate or a bad byte becomes U+FFFD.
 * Writes a terminating 0; returns the units written without it, or -1 if dst is too small. */
int slit__utf8_from16(char *dst, int cap, const wchar_t *src, int n);
int slit__utf16_from8(wchar_t *dst, int cap, const char *src, int n);

/* Contrast (D10). Colours are 0xRRGGBB. */
int slit__luma(unsigned rgb);                 /* relative luminance x 10000 */
int slit__contrast100(unsigned a, unsigned b);/* ratio x 100: 450 is 4.5:1 */
unsigned slit__text_on(unsigned fill);        /* 0x000000 or 0xFFFFFF */

#endif
