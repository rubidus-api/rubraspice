/* L2 boxes (RFC-0001 D1 on RFC-0002's flow): one box kind with an optional behaviour, the look
 * table (D10) and the glyph table. Platform-free: a box's state gives a fill, a text colour,
 * a font and the text shown; painting goes through L1. */
#ifndef SLIT_GUI_BOX_H
#define SLIT_GUI_BOX_H
#include "port.h"

/* Behaviours in the core. EDIT opens the edit area (RFC-0002); KEYS, CAPTURE and MENU belong to
 * their modules and join this list there. */
enum { SLIT__B_NONE, SLIT__B_PRESS, SLIT__B_TOGGLE, SLIT__B_PICK, SLIT__B_RANGE, SLIT__B_EDIT,
       SLIT__B_METER, SLIT__B_CAPTURE };
enum { SLIT__PICK_RADIO, SLIT__PICK_CHOICE, SLIT__PICK_TAB };                  /* PICK's form */
enum { SLIT__S_NORMAL, SLIT__S_MUTED, SLIT__S_HEADING, SLIT__S_ERROR, SLIT__S_KEY,
       SLIT__S_SUCCESS, SLIT__S_WARN, SLIT__S_BOLD = 0x10 };                   /* style */
enum { SLIT__BF_DISABLED = 1, SLIT__BF_DEFAULT = 2, SLIT__BF_CANCEL = 4, SLIT__BF_MULTILINE = 8,
       SLIT__BF_RGB = 16 /* fill with rgb: a swatch */,
       SLIT__BF_ALIGN_LEFT = 32, SLIT__BF_ALIGN_CENTER = 64, SLIT__BF_ALIGN_RIGHT = 128,
       SLIT__BF_EDIT_INLINE = 256, SLIT__BF_EDIT_NOWRAP = 512, SLIT__BF_EDIT_DOCKED = 1024,
       SLIT__BF_EDIT_LIVE = 2048 };

/* Look roles (D10): plan theme-inanis' values, as gates_gui_lib's theme carries them. */
enum { SLIT__C_BG, SLIT__C_BG2, SLIT__C_BG3, SLIT__C_EDIT_BG, SLIT__C_FG, SLIT__C_MUTED,
       SLIT__C_LINE, SLIT__C_ACCENT, SLIT__C_ON_ACCENT, SLIT__C_SELECT, SLIT__C_DANGER,
       SLIT__C_RING, SLIT__C_SUCCESS, SLIT__C_WARN, SLIT__C_COUNT };
typedef struct { unsigned c[SLIT__C_COUNT]; } slit__look;
extern const slit__look slit__look_light, slit__look_dark;

typedef struct {
    int id, index;
    const wchar_t *text; int len;           /* the label; an EDIT box shows buf instead */
    unsigned char kind;                     /* SLIT__BOX, SLIT__BREAK, SLIT__FILL (flow.h) */
    unsigned char behaviour, form, style;
    unsigned flags, rgb;                    /* rgb: the fill with SLIT__BF_RGB */
    int value, min, max, step, group;       /* TOGGLE, PICK radio and tab: 0/1 (one box per tab);
                                               PICK choice: min..max; RANGE */
    const wchar_t *const *choices;          /* PICK choice: value indexes these (min..max) */
    wchar_t *buf; int cap;                  /* EDIT: the program's buffer */
    int width;                              /* px; 0: content */
} slit__box;

/* The glyph table (D10): equal-width geometric shapes by default, alternate Unicode set with UNICODE_GLYPHS. */
enum { SLIT__G_ON, SLIT__G_OFF, SLIT__G_RADIO_ON, SLIT__G_RADIO_OFF, SLIT__G_PREV, SLIT__G_NEXT,
       SLIT__G_FULL, SLIT__G_EMPTY, SLIT__G_UP, SLIT__G_DOWN, SLIT__G_COUNT };
const wchar_t *slit__glyph(int unicode, int g);

/* The text a box shows: "\x25A0 Mute", "< 2-set >", "\x25A0...\x25A1 60". Returns its length, or -1
 * if out (cap units, a 0 added) is too small. */
int slit__box_label(const slit__box *b, int unicode, wchar_t *out, int cap);
/* Overflow-safe 0..10 gauge cells for a RANGE value within lo..hi (no 64-bit divide). */
int slit__range_full(int val, int lo, int hi);
/* Overflow-safe horizontal fill span [l, r) in pixels for a METER box; 0 if empty. */
int slit__meter_fill_px(int val, int lo, int hi, int width, int *l_out, int *r_out);

/* Focus, pressed, hover: the state's look. has_fill 0 means the panel's background shows. */
enum { SLIT__ST_FOCUS = 1, SLIT__ST_PRESSED = 2, SLIT__ST_HOVER = 4 };
typedef struct { int has_fill; unsigned fill, fg; int font; } slit__paint;
slit__paint slit__box_paint(const slit__box *b, unsigned state, const slit__look *k);

/* Takes part in focus and the router: a behaviour, not disabled. */
int slit__box_focusable(const slit__box *b);

#endif
