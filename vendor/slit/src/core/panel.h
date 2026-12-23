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
enum { SLIT__M_SHIFT = 1, SLIT__M_CTRL = 2, SLIT__M_ALT = 4, SLIT__M_WIN = 8 };

/* What reaches the program (RFC-0001 D3's on_event). kind is the box's behaviour; for EDIT,
 * text is the box's buffer after commit. */
typedef struct { int kind, id, index, value; const wchar_t *text; } slit__event;

typedef struct slit__panel slit__panel;
typedef struct {
    int  (*label)(const slit__box *b, int active, wchar_t *out, int cap);
    int  (*key)(slit__panel *p, unsigned vk, unsigned mods, int is_up, int extended, slit__event *e);
    int  (*activate)(slit__panel *p, int box);
    void (*cancel)(slit__panel *p);
} slit__capture_ops;

struct slit__panel {
    slit__box *box; int n;                  /* the described boxes (the caller's arena) */
    slit__item *items; wchar_t *labels; int label_cap;  /* n items; labels hold their text */
    slit__frag *frags; int frag_cap, nfrag, lines;
    slit__flow_metrics m;                   /* m.width is set by layout */
    int bar_w, arrow_h, min_thumb;          /* the scroll bar, px */
    int ring;                               /* the focus ring's width, px (fills, D10) */
    int pad_x, pad_y;                       /* outer content margins, px */
    int edit_lines, multi_lines;            /* the edit area's height in lines; 0: none */
    int unicode;                            /* the glyph set */
    int no_wrap;                            /* 1: leave lines unwrapped for horizontal scroll */
    int tight;                              /* 1: pack boxes by gap without 4U tab-stop alignment */
    int framed;                             /* 1: 1 px LINE frame around view (for POPUPs) */
    int inline_edit;                        /* 1: force EDIT controls in place over their box */
    int docked_edit;                        /* 1: dock EDIT controls in bottom bar unless EDIT_INLINE */
    const slit__look *look;
    const wchar_t *status; int status_len;  /* the idle edit line */
    /* state */
    slit__rect view, content, edit_area, edit_box;
    slit__rect edit_hdr, edit_ok, edit_cancel, edit_grip;
    slit__rect edit_user, edit_drag_start;
    slit__scrollbar sb; int has_bar;
    slit__hscrollbar hsb; int has_hbar;
    int top, visible;
    int scroll_x, content_w, view_w;
    int focus, fid, findex;                 /* the focused box (-1: none) and its identity */
    int editing, eid, eindex;               /* the box in the edit area (-1: none) */
    unsigned edit_sum;                      /* the buffer's sum when opened: leaving unchanged is silent */
    int click_again;                        /* a click that committed with an event: send it again after */
    int edit_custom, edit_dock_h;           /* inline custom rect active; docked multiline height override */
    int edit_drag_mode, edit_drag_x, edit_drag_y;
    int edit_btn_hover, edit_btn_press;     /* 1: commit ok, 2: cancel */
    int drag, drag_off;                     /* 1: v thumb, 2: h thumb, 3: range, 4: edit move, 5: edit resize */
    int hover, hover_sb, hover_hsb;         /* hovered box (-1: none) and scrollbar hits */
    int pressed, press_inside;              /* held box (-1: none) while pointer is down */
    int press_sb, press_hsb;                /* held scrollbar arrow button */
    int show_keys;                          /* 1 while Alt is held to reveal access keys */
    const slit__capture_ops *cap_ops;       /* optional module hook (src/mod/capture.c) */
    int capturing, cid, cindex;             /* active capture box (-1: none) */
    int keys_live;                          /* the first enabled KEYS box (-1: none), set by layout */
    unsigned cap_pending_mod;
    wchar_t cap_text[64];
};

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
int slit__panel_hover(slit__panel *p, int x, int y);
int slit__panel_hover_leave(slit__panel *p);
int slit__panel_down(slit__panel *p, const slit__port *port, int x, int y, slit__event *e);
int slit__panel_move(slit__panel *p, const slit__port *port, int x, int y, slit__event *e);
int slit__panel_up(slit__panel *p, const slit__port *port, int x, int y, slit__event *e);
int slit__panel_cancel_press(slit__panel *p);
int slit__panel_drag(slit__panel *p, int y);
int slit__panel_hdrag(slit__panel *p, int x);
void slit__panel_drag_end(slit__panel *p);
int slit__panel_edit_cursor(const slit__panel *p, int x, int y); /* 0: arrow, 1: move, 2: WE, 3: NS, 4: NWSE */
int slit__panel_wheel(slit__panel *p, int notches);      /* + up; up to 3 lines a notch (clamped to visible) */
int slit__panel_hwheel(slit__panel *p, int notches);     /* + right */
int slit__panel_alt(slit__panel *p, int on);

/* The edit area (RFC-0002). Open on an EDIT box: L1 shows the native box with its text. A click,
 * Enter, F2, or keyboard focus arriving (Tab, arrows, Alt+key) opens it. While it is open the
 * native box sends Enter, Ctrl+Enter, Esc, Tab, and in one line Up and Down, here. */
int slit__panel_edit_open(slit__panel *p, const slit__port *port, int box);
/* Keyboard focus arrived: open the focused EDIT box, unless it is a docked multi-line one. */
int slit__panel_focus_open(slit__panel *p, const slit__port *port);
int slit__panel_edit_live(slit__panel *p, const wchar_t *text, int len, slit__event *e);
int slit__panel_edit_end(slit__panel *p, const slit__port *port, int commit, slit__event *e);
int slit__panel_capture_key(slit__panel *p, unsigned vk, unsigned mods, int is_up, int extended, slit__event *e);
void slit__panel_capture_cancel(slit__panel *p);

/* Scroll so box b's lines and horizontal span are visible. */
void slit__panel_reveal(slit__panel *p, int b);
/* Computes box b's on-screen client rect (first fragment). Returns 1 if visible, 0 otherwise. */
int slit__panel_box_rect(const slit__panel *p, int b, slit__rect *out);
int slit__panel_find_box_rect(const slit__panel *p, int id, int index, slit__rect *out);

#endif
