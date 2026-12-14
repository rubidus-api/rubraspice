/* L2 flow layout (RFC-0002): equal-height boxes that wrap, breaks and fills, vertical scrolling
 * by whole lines. Platform-free; measures through L1. All numbers here are pixels: the caller
 * converts DIPs once with slit__px. */
#ifndef SLIT_GUI_FLOW_H
#define SLIT_GUI_FLOW_H
#include "port.h"

enum { SLIT__BOX, SLIT__BREAK, SLIT__FILL };

typedef struct {
    const wchar_t *text; int len;
    int width;              /* px; 0: the text's width plus padding */
    unsigned char kind, font, key, key_explicit;
} slit__item;

/* One drawn piece: a box, a fill, or a line's piece of a long box's text. */
typedef struct { int item, start, len, line; slit__rect r; } slit__frag;

typedef struct {
    int width;              /* content width, px (the scroll bar excluded) */
    int line_h;             /* every line's height, px */
    int pad;                /* text padding inside a box, left and right, px */
    int gap;                /* between boxes on a line, px */
    int cell;               /* base grid unit U (0: none); auto box widths round up to cell */
    int tab;                /* tab-stop step T (0: none); boxes before a fill snap x to tab */
} slit__flow_metrics;

/* Lays the items out into frags (at most cap). Returns the number of frags, or -1 if cap is too
 * small; *lines gets the line count. A box wider than the line is cut at word boundaries (or,
 * with no space, where it stops fitting; never inside a surrogate pair). Fills share what a line
 * leaves over, so a box after a fill sits at the right. */
int slit__flow(const slit__port *p, const slit__item *it, int n, const slit__flow_metrics *m,
               slit__frag *frags, int cap, int *lines);
/* Variant with optional no_wrap: leaves lines unwrapped so content can scroll horizontally. */
int slit__flow_ex(const slit__port *p, const slit__item *it, int n, const slit__flow_metrics *m,
                  int no_wrap, slit__frag *frags, int cap, int *lines);

/* Scrolling: the first visible line, clamped so the last page is full. */
int slit__scroll_clamp(int top, int lines, int visible);

/* The bar at the right of view (RFC-0002): a track, a thumb, and both arrows at the bottom,
 * up above down. Returns 0 (no bar) when everything fits. */
typedef struct { slit__rect bar, track, thumb, up, down; } slit__scrollbar;
int slit__scrollbar_layout(slit__rect view, int bar_w, int arrow_h, int min_thumb,
                           int lines, int visible, int top, slit__scrollbar *sb);
enum { SLIT__HIT_NONE, SLIT__HIT_UP, SLIT__HIT_DOWN, SLIT__HIT_THUMB, SLIT__HIT_PAGE_UP, SLIT__HIT_PAGE_DOWN };
int slit__scrollbar_hit(const slit__scrollbar *sb, int x, int y);

/* The horizontal bar at the bottom of view: track, thumb, and both arrows at the right (left
 * beside right). Reuses SLIT__HIT_* (UP=left, DOWN=right, PAGE_UP=page-left, PAGE_DOWN=page-right). */
typedef struct { slit__rect bar, track, thumb, left, right; } slit__hscrollbar;
int slit__hscrollbar_layout(slit__rect view, int bar_h, int arrow_w, int min_thumb,
                            int content_w, int view_w, int scroll_x, slit__hscrollbar *sb);
int slit__hscrollbar_hit(const slit__hscrollbar *sb, int x, int y);

/* Which frag is under (x, y) in flow coordinates (scroll already added); -1 for none. */
int slit__flow_hit(const slit__frag *f, int n, int x, int y);

#endif
