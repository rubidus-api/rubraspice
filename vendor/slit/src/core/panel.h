/* L2 panel (RFC-0002 on RFC-0001 D3, D6, D7): a window's boxes laid out as a flow, painted
 * through L1, and one router for keys, clicks and the wheel. The edit area (one native box at
 * the bottom, opened through L1) is the only place text is typed. Platform-free. */
#ifndef SLIT_GUI_PANEL_H
#define SLIT_GUI_PANEL_H
#include "box.h"
#include "flow.h"

/* Keys: the Windows virtual-key numbers, so L1 passes them through. */
enum { SLIT__K_TAB = 0x09, SLIT__K_ENTER = 0x0D, SLIT__K_ESC = 0x1B, SLIT__K_SPACE = 0x20,
       SLIT__K_PGUP = 0x21, SLIT__K_PGDN = 0x22, SLIT__K_END = 0x23, SLIT__K_HOME = 0x24,
       SLIT__K_LEFT = 0x25, SLIT__K_UP = 0x26, SLIT__K_RIGHT = 0x27, SLIT__K_DOWN = 0x28,
       SLIT__K_F2 = 0x71 };
enum { SLIT__M_SHIFT = 1, SLIT__M_CTRL = 2, SLIT__M_ALT = 4 };

/* What reaches the program (RFC-0001 D3's on_event). kind is the box's behaviour; for EDIT,
 * text is the box's buffer after commit. */
typedef struct { int kind, id, index, value; const wchar_t *text; } slit__event;

typedef struct {
    slit__box *box; int n;                  /* the described boxes (the caller's arena) */
    slit__item *items; wchar_t *labels; int label_cap;  /* n items; labels hold their text */
    slit__frag *frags; int frag_cap, nfrag, lines;
    slit__flow_metrics m;                   /* m.width is set by layout */
    int bar_w, arrow_h, min_thumb;          /* the scroll bar, px */
    int ring;                               /* the focus ring's width, px (fills, D10) */
    int edit_lines, multi_lines;            /* the edit area's height in lines; 0: none */
    int unicode;                            /* the glyph set */
    const slit__look *look;
    const wchar_t *status; int status_len;  /* the idle edit line */
    /* state */
    slit__rect view, content, edit_area;
    slit__scrollbar sb; int has_bar;
    int top, visible;
    int focus, fid, findex;                 /* the focused box (-1: none) and its identity */
    int editing, eid, eindex;               /* the box in the edit area (-1: none) */
    int drag, drag_off;                     /* scrollbar thumb drag */
} slit__panel;

/* Zeroes the state: no focus, no edit, top line 0. Call once before the first layout. */
void slit__panel_init(slit__panel *p);
/* Sets pixel metrics for line height, grid cell/tab, padding, gap and scrollbar from text height, cell width, DPI and touch mode. */
void slit__panel_metrics(slit__panel *p, int text_h, int cell, int dpi, int touch);

/* After describe: (re)builds labels and the layout for view. Keeps top, clamped; keeps focus if
 * the same id and index is still there (D3), else the next focusable box. Returns -1 if frags
 * or labels are too small (the panel keeps nothing drawn), else 0. */
int slit__panel_layout(slit__panel *p, const slit__port *port, slit__rect view);
void slit__panel_paint(const slit__panel *p, const slit__port *port);

/* The router. Each returns 1 if it consumed the input, 0 to pass it on; *e gets kind 0 unless
 * the program must hear of it. The caller repaints after a consumed input. */
int slit__panel_key(slit__panel *p, const slit__port *port, unsigned vk, unsigned mods, slit__event *e);
int slit__panel_click(slit__panel *p, const slit__port *port, int x, int y, slit__event *e);
int slit__panel_drag(slit__panel *p, int y);
void slit__panel_drag_end(slit__panel *p);
int slit__panel_wheel(slit__panel *p, int notches);      /* + up; 3 lines a notch */

/* The edit area (RFC-0002). Open on an EDIT box: L1 shows the native box with its text. While
 * it is open the native box sends Enter, Ctrl+Enter, Esc and Tab here (slit__panel_key does). */
int slit__panel_edit_open(slit__panel *p, const slit__port *port, int box);
int slit__panel_edit_end(slit__panel *p, const slit__port *port, int commit, slit__event *e);

/* Scroll so box b's lines are visible. */
void slit__panel_reveal(slit__panel *p, int b);

#endif
