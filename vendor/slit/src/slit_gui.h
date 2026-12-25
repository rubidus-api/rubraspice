/* SlitGUI: a minimal Win32 UI library. The public header of the core (RFC-0001, RFC-0002).
 *
 * A window is a flow of equal-height boxes that wrap by width, with breaks and fills; text is
 * typed only in the edit area at the bottom. Every SlitGUI surface — top-level PANEL, embedded
 * CHILD pane/control, POPUP, or OVERLAY — is an ordinary Win32 HWND: use slit_gui_create_* +
 * slit_gui_run for zero-boilerplate creation, or create your own HWND and WndProc and bind with
 * slit_gui_attach + slit_gui_handle_msg to mix freely with WinAPI.
 * One thread: call everything on the window's thread. */
#ifndef SLIT_GUI_H
#define SLIT_GUI_H
#include <windows.h>
#include <stdbool.h>

typedef struct slit_gui_win slit_gui_win;
typedef enum { SLIT_GUI_PANEL, SLIT_GUI_POPUP, SLIT_GUI_OVERLAY, SLIT_GUI_CHILD } slit_gui_kind;
typedef enum { SLIT_GUI_OK, SLIT_GUI_E_ARG, SLIT_GUI_E_THREAD, SLIT_GUI_E_STATE,
               SLIT_GUI_E_FULL, SLIT_GUI_E_SYSTEM } slit_gui_status;

/* What a box does. NONE is text: a label, a heading, a note. */
typedef enum { SLIT_GUI_B_NONE, SLIT_GUI_B_PRESS, SLIT_GUI_B_TOGGLE, SLIT_GUI_B_PICK,
               SLIT_GUI_B_RANGE, SLIT_GUI_B_EDIT, SLIT_GUI_B_METER, SLIT_GUI_B_CAPTURE,
               SLIT_GUI_B_KEYS } slit_gui_behaviour;
enum { SLIT_GUI_RADIO, SLIT_GUI_CHOICE, SLIT_GUI_TAB };                       /* PICK's form */
enum { SLIT_GUI_NORMAL, SLIT_GUI_MUTED, SLIT_GUI_HEADING, SLIT_GUI_ERROR, SLIT_GUI_KEY,
       SLIT_GUI_SUCCESS, SLIT_GUI_WARN, SLIT_GUI_BOLD = 0x10 };               /* style */
enum { SLIT_GUI_DISABLED = 1, SLIT_GUI_DEFAULT = 2, SLIT_GUI_CANCEL = 4,      /* box flags */
       SLIT_GUI_MULTILINE = 8, SLIT_GUI_SWATCH = 16,
       SLIT_GUI_ALIGN_LEFT = 32, SLIT_GUI_ALIGN_CENTER = 64, SLIT_GUI_ALIGN_RIGHT = 128,
       SLIT_GUI_EDIT_INLINE = 256, SLIT_GUI_EDIT_NOWRAP = 512, SLIT_GUI_EDIT_DOCKED = 1024,
       SLIT_GUI_EDIT_LIVE = 2048, SLIT_GUI_KEYS_UPPER = 4096,
       SLIT_GUI_EDIT_MASKED = 8192 };

typedef struct slit_gui_box {
    int id, index;                  /* identity across rebuilds; plain text may leave both 0 */
    const wchar_t *text; int len;   /* len -1: up to the terminating 0 */
    int behaviour;                  /* slit_gui_behaviour */
    int form;                       /* PICK: RADIO, CHOICE or TAB */
    int style;                      /* NORMAL MUTED HEADING ERROR KEY, | BOLD */
    unsigned flags;                 /* DISABLED DEFAULT CANCEL MULTILINE SWATCH */
    COLORREF swatch;                /* the fill with SWATCH; the text turns black or white */
    int value, min, max, step;      /* TOGGLE, RADIO, TAB: 0 or 1; CHOICE: min..max; RANGE */
    int group;                      /* RADIO and TAB: one chosen per group */
    const wchar_t *const *choices;  /* CHOICE: the texts of min..max */
    wchar_t *buf; int cap;          /* EDIT, KEYS: the program's buffer, 0-terminated */
    int width;                      /* DIPs; 0: the text's width. Fixed widths make columns */
    const wchar_t *accept;          /* KEYS: the characters it takes (kept, not copied); 0: any printable */
} slit_gui_box;

typedef struct slit_gui_event {
    int id, index;
    int kind;                       /* the box's behaviour */
    int value;                      /* TOGGLE, PICK, RANGE: the new value; EDIT: 0 commit, 1 live;
                                       KEYS: 0 changed, 1 Enter, 2 Esc (the text is kept) */
    const wchar_t *text;            /* EDIT, KEYS: the buffer */
} slit_gui_event;

enum { SLIT_GUI_UNICODE_GLYPHS = 1, SLIT_GUI_UNOWNED = 2, SLIT_GUI_COMPACT = 4, SLIT_GUI_TOUCH = 8,
       SLIT_GUI_QUIT_ON_CLOSE = 16, SLIT_GUI_NO_WRAP = 32, SLIT_GUI_FOCUSABLE = 64,
       SLIT_GUI_TIGHT = 128, SLIT_GUI_HIDDEN = 256, SLIT_GUI_INLINE_EDIT = 512,
       SLIT_GUI_DOCKED_EDIT = 1024 };
typedef enum { SLIT_GUI_THEME_SYSTEM, SLIT_GUI_THEME_LIGHT, SLIT_GUI_THEME_DARK } slit_gui_theme;
/* Built-in palettes, each with a light and a dark theme; new ones are appended. */
typedef enum { SLIT_GUI_PALETTE_INANIS, SLIT_GUI_PALETTE_PLAIN, SLIT_GUI_PALETTE_DOCUMENT } slit_gui_palette;
/* Key-code modifier masks for SLIT_GUI_B_CAPTURE / slit_gui_key_name (low 16 bits hold Win32 VK). */
enum { SLIT_GUI_MOD_SHIFT = 0x00010000u, SLIT_GUI_MOD_CTRL = 0x00020000u,
       SLIT_GUI_MOD_ALT   = 0x00040000u, SLIT_GUI_MOD_WIN  = 0x00080000u };
#define SLIT_GUI_KEY_CODE(vk, mods) (((unsigned)(vk) & 0xFFFFu) | ((unsigned)(mods) & 0xFFFF0000u))
typedef struct slit_gui_desc {
    slit_gui_kind kind;
    const wchar_t *title;
    void (*describe)(slit_gui_win *w, void *user);                          /* puts boxes only */
    bool (*on_event)(slit_gui_win *w, const slit_gui_event *e, void *user); /* true: describe again */
    void (*on_close)(slit_gui_win *w, void *user);
    void *user;
    HWND owner;                     /* parent HWND for CHILD; owner HWND for POPUP/OVERLAY (optional if UNOWNED) */
    unsigned flags;
    int font_dip;                   /* 0: 12 DIPs (9 pt) */
    int width_dip, height_dip;      /* client area; 0: 360x240 for PANEL, fit for POPUP/OVERLAY, parent-sized for CHILD */
    int max_boxes, text_units;      /* the arena; 0: 128 boxes, 4096 UTF-16 units of text */
    int edit_lines, multi_lines;    /* the edit area; 0, 0: 1/6 for PANEL, 0/0 (none) for CHILD/POPUP/OVERLAY */
    slit_gui_palette palette;       /* 0: inanis */
} slit_gui_desc;

/* ---- windows ---- */
slit_gui_status slit_gui_attach(HWND hwnd, const slit_gui_desc *d, slit_gui_win **out); /* bind to caller HWND (GWLP_USERDATA untouched) */
bool            slit_gui_handle_msg(slit_gui_win *w, HWND h, UINT msg, WPARAM wp, LPARAM lp, LRESULT *out);
slit_gui_status slit_gui_detach(slit_gui_win *w);
slit_gui_status slit_gui_create(const slit_gui_desc *d, slit_gui_win **out);   /* convenience wrapper: PANEL/CHILD shown unless HIDDEN; POPUP/OVERLAY hidden */

/* Symmetric 4-role syntactic sugar over slit_gui_create. */
static inline slit_gui_status slit_gui_create_panel(
    const wchar_t *title,
    void (*describe)(slit_gui_win *w, void *user),
    bool (*on_event)(slit_gui_win *w, const slit_gui_event *e, void *user),
    void *user, int width_dip, int height_dip, slit_gui_win **out) {
    slit_gui_desc d = {
        .kind = SLIT_GUI_PANEL, .title = title,
        .describe = describe, .on_event = on_event, .user = user,
        .flags = SLIT_GUI_QUIT_ON_CLOSE,
        .width_dip = width_dip, .height_dip = height_dip,
    };
    return slit_gui_create(&d, out);
}
static inline slit_gui_status slit_gui_create_child(
    HWND parent,
    void (*describe)(slit_gui_win *w, void *user),
    bool (*on_event)(slit_gui_win *w, const slit_gui_event *e, void *user),
    void *user, slit_gui_win **out) {
    slit_gui_desc d = {
        .kind = SLIT_GUI_CHILD, .owner = parent,
        .describe = describe, .on_event = on_event, .user = user,
    };
    return slit_gui_create(&d, out);
}
static inline slit_gui_status slit_gui_create_popup(
    HWND owner,
    void (*describe)(slit_gui_win *w, void *user),
    bool (*on_event)(slit_gui_win *w, const slit_gui_event *e, void *user),
    void *user, slit_gui_win **out) {
    slit_gui_desc d = {
        .kind = SLIT_GUI_POPUP, .owner = owner,
        .describe = describe, .on_event = on_event, .user = user,
    };
    return slit_gui_create(&d, out);
}
static inline slit_gui_status slit_gui_create_overlay(
    HWND owner,
    void (*describe)(slit_gui_win *w, void *user),
    void *user, slit_gui_win **out) {
    slit_gui_desc d = {
        .kind = SLIT_GUI_OVERLAY, .owner = owner,
        .describe = describe, .user = user,
    };
    return slit_gui_create(&d, out);
}
static inline int slit_gui_run(void) {
    MSG msg = { 0 };
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
slit_gui_status slit_gui_show_at(slit_gui_win *w, RECT anchor); /* screen pixels (D11); POPUP/OVERLAY */
slit_gui_status slit_gui_show(slit_gui_win *w);
slit_gui_status slit_gui_hide(slit_gui_win *w);
bool            slit_gui_visible(const slit_gui_win *w);
slit_gui_status slit_gui_close(slit_gui_win *w);       /* on_close runs; w is gone after */
slit_gui_status slit_gui_invalidate(slit_gui_win *w);  /* state changed elsewhere: describe again */
slit_gui_status slit_gui_set_status(slit_gui_win *w, const wchar_t *text);   /* the idle edit line */
slit_gui_status slit_gui_set_theme(slit_gui_win *w, slit_gui_theme theme);   /* system, light or dark */
slit_gui_status slit_gui_set_palette(slit_gui_win *w, slit_gui_palette palette);   /* inanis, plain, document */
slit_gui_status slit_gui_edit_open(slit_gui_win *w, int id, int index);      /* as a click on it */
HWND slit_gui_hwnd(const slit_gui_win *w);
int  slit_gui_px(const slit_gui_win *w, int dip);      /* the one DIP conversion (D11) */
bool slit_gui_box_rect(const slit_gui_win *w, int id, int index, RECT *out_rect); /* client px; false if hidden/absent */

/* ---- inside describe ---- */
slit_gui_status slit_gui_put(slit_gui_win *w, const slit_gui_box *b);   /* copies b and its text */
slit_gui_status slit_gui_break(slit_gui_win *w);       /* ends the line */
slit_gui_status slit_gui_fill(slit_gui_win *w);        /* takes the rest of the line */

/* One-line conveniences, each a single put. */
static inline slit_gui_status slit_gui_text(slit_gui_win *w, const wchar_t *text, int style) {
    slit_gui_box b = { .text = text, .len = -1, .style = style }; return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_button(slit_gui_win *w, int id, const wchar_t *label, unsigned flags) {
    slit_gui_box b = { .id = id, .text = label, .len = -1, .behaviour = SLIT_GUI_B_PRESS, .flags = flags }; return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_check(slit_gui_win *w, int id, const wchar_t *label, bool on) {
    slit_gui_box b = { .id = id, .text = label, .len = -1, .behaviour = SLIT_GUI_B_TOGGLE, .value = on }; return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_radio(slit_gui_win *w, int id, int group, const wchar_t *label, bool on) {
    slit_gui_box b = { .id = id, .text = label, .len = -1, .behaviour = SLIT_GUI_B_PICK, .form = SLIT_GUI_RADIO, .group = group, .value = on };
    return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_tab(slit_gui_win *w, int id, int group, const wchar_t *label, bool on) {
    slit_gui_box b = { .id = id, .text = label, .len = -1, .behaviour = SLIT_GUI_B_PICK, .form = SLIT_GUI_TAB, .group = group, .value = on };
    return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_choice(slit_gui_win *w, int id, const wchar_t *const *choices, int n, int value) {
    slit_gui_box b = { .id = id, .behaviour = SLIT_GUI_B_PICK, .form = SLIT_GUI_CHOICE, .choices = choices, .max = n - 1, .value = value };
    return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_range(slit_gui_win *w, int id, int value, int lo, int hi, int step) {
    slit_gui_box b = { .id = id, .behaviour = SLIT_GUI_B_RANGE, .value = value, .min = lo, .max = hi, .step = step };
    return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_slider(slit_gui_win *w, int id, const wchar_t *text,
                                              int value, int lo, int hi, int step, int width_dip) {
    slit_gui_box b = { .id = id, .text = text, .len = -1, .behaviour = SLIT_GUI_B_RANGE,
                       .value = value, .min = lo, .max = hi, .step = step, .width = width_dip };
    return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_edit(slit_gui_win *w, int id, wchar_t *buf, int cap, unsigned flags) {
    slit_gui_box b = { .id = id, .behaviour = SLIT_GUI_B_EDIT, .buf = buf, .cap = cap, .flags = flags }; return slit_gui_put(w, &b);
}
static inline slit_gui_status slit_gui_meter(slit_gui_win *w, const wchar_t *text, int value, int max, int width_dip) {
    slit_gui_box b = { .text = text, .len = -1, .behaviour = SLIT_GUI_B_METER, .value = value, .max = max, .width = width_dip };
    return slit_gui_put(w, &b);
}

/* ---- capture module (src/mod/capture.c; linked only when called) ---- */
slit_gui_status slit_gui_capture(slit_gui_win *w, int id, unsigned vk_mods, unsigned flags);
int             slit_gui_key_name(unsigned vk_mods, wchar_t *out, int cap);

/* ---- keys module (src/mod/keys.c; linked only when called) ----
 * A KEYS box in a window that never takes focus (a POPUP): the program feeds it from its own key
 * sink. Feed goes to the window's first enabled KEYS box. feed_char appends an accepted character
 * (UPPER folds a-z first) and consumes a refused one; feed_key takes Backspace, Enter and Esc.
 * A key held with Ctrl, Alt or Win (SLIT_GUI_MOD_*), any other key, and a window with no KEYS box
 * give SLIT_GUI_PASS. */
enum { SLIT_GUI_PASS = 0, SLIT_GUI_CONSUMED = 1 };
static inline slit_gui_status slit_gui_keys(slit_gui_win *w, int id, wchar_t *buf, int cap,
                                            const wchar_t *accept, unsigned flags) {
    slit_gui_box b = { .id = id, .behaviour = SLIT_GUI_B_KEYS, .buf = buf, .cap = cap, .accept = accept, .flags = flags };
    return slit_gui_put(w, &b);
}
int slit_gui_feed_char(slit_gui_win *w, wchar_t ch);
int slit_gui_feed_key(slit_gui_win *w, unsigned vk, unsigned mods);

/* ---- uia module (src/mod/uia.c; linked only when called) ----
 * Optional UI Automation provider (RFC-0001 D12): answers WM_GETOBJECT(UiaRootObjectId) with
 * one IRawElementProviderSimple describing the focused box, loading UIAutomationCore.dll and
 * oleaut32.dll on demand on the first client query. Idempotent on a window. */
slit_gui_status slit_gui_uia_enable(slit_gui_win *w);

/* ---- hook module (src/mod/hook.c; linked only when called) ----
 * Optional low-level navigation hook (RFC-0001 D7, WH_KEYBOARD_LL, off by default): while w is
 * visible, intercepts the selected disjoint navigation key groups so they do not reach the app
 * behind a non-activating popup, and posts them to w's key router. Ignores injected keys and
 * keys held with Ctrl/Alt/Win; consumes a key-up iff its key-down was consumed. key_mask 0
 * disables and unhooks; hiding, closing or detaching w unhooks automatically. */
enum {
    SLIT_GUI_HOOK_ARROWS    = 1,   /* Left, Up, Right, Down */
    SLIT_GUI_HOOK_PAGE      = 2,   /* PgUp, PgDn, Home, End */
    SLIT_GUI_HOOK_ENTER_ESC = 4,   /* Enter, Esc */
    SLIT_GUI_HOOK_TAB       = 8,   /* Tab */
    SLIT_GUI_HOOK_DIGITS    = 16,  /* '0'..'9' and Numpad 0..9 */
};
slit_gui_status slit_gui_hook_nav(slit_gui_win *w, unsigned key_mask);

/* ---- native module (src/mod/native.c; linked only when called) ----
 * Dark mode for a window of ordinary Win32 controls, in SlitGUI's colours. Call it once the
 * window has its controls; it subclasses hwnd until hwnd is destroyed. Light and high contrast
 * leave the controls as Windows draws them. Calling again changes the settings and covers
 * controls made since. A top-level window follows a system change by itself; a child window
 * does not hear of one. Buttons, check boxes and combo boxes turn dark only in a program whose
 * manifest asks for common controls version 6 (examples/native.manifest). Popup menus and message boxes stay as Windows draws them. */
typedef struct slit_gui_native_look {
    bool dark;                              /* false also in high contrast (the colours are then the system's) */
    COLORREF back, field, raised;           /* the window, an input field, a pressed or open part */
    COLORREF text, muted, line;
} slit_gui_native_look;
enum { SLIT_GUI_NATIVE_TITLE = 1 };         /* flags: only the title bar; the program paints the rest */
typedef struct slit_gui_native_desc {
    slit_gui_theme theme;
    slit_gui_palette palette;
    unsigned flags;
    /* 0, or: runs during attach and after each change, for what a control does not ask its parent
     * about (Rich Edit) and for the program's own painting. */
    void (*changed)(HWND hwnd, const slit_gui_native_look *look, void *user);
    void *user;
} slit_gui_native_desc;
slit_gui_status slit_gui_native_attach(HWND hwnd, const slit_gui_native_desc *d);   /* d 0: all defaults */
slit_gui_status slit_gui_native_look_now(slit_gui_theme theme, slit_gui_palette palette, slit_gui_native_look *out);

/* ---- dialogs module (src/mod/dialogs.c; linked only when called) ----
 * A modal question in SlitGUI's look, in place of MessageBoxW: the owner is disabled while it is
 * open. Call it from on_event or your own code, never from describe. Left, Right and Tab move, Enter
 * and Space press, a button's & letter presses it (with or without Alt), Ctrl+C copies the text. */
typedef struct slit_gui_dialog {
    const wchar_t *title, *text;    /* text: '\n' ends a line, long lines wrap; cut at 16,384 units */
    int style;                      /* the first line's: NORMAL, HEADING, SUCCESS; ERROR and WARN also sound */
    const wchar_t *const *buttons;  /* 1 to 4 labels, copied; 0: one "OK" */
    int count;
    int def, cancel;                /* indexes. def has the focus. cancel: Esc and the close button; -1 or
                                       def: they do nothing (a single button is always its own cancel) */
    slit_gui_theme theme;
    slit_gui_palette palette;
    int width_dip;                  /* 0: 360 */
} slit_gui_dialog;
int  slit_gui_ask(HWND owner, const slit_gui_dialog *d);   /* the button's index; -1: not shown, or its owner is gone */
/* One text box above the buttons, holding buf. true: def was chosen (Enter in the box too) and buf has
 * the text; else buf is unchanged. edit_flags: 0 or SLIT_GUI_EDIT_MASKED. */
bool slit_gui_ask_text(HWND owner, const slit_gui_dialog *d, wchar_t *buf, int cap, unsigned edit_flags);
static inline int slit_gui_message(HWND owner, const wchar_t *title, const wchar_t *text, int style) {
    slit_gui_dialog d = { .title = title, .text = text, .style = style }; return slit_gui_ask(owner, &d);
}
static inline bool slit_gui_confirm(HWND owner, const wchar_t *title, const wchar_t *text,
                                    const wchar_t *yes, const wchar_t *no) {
    const wchar_t *b[] = { yes, no };
    slit_gui_dialog d = { .title = title, .text = text, .buttons = b, .count = 2, .cancel = 1 };
    return slit_gui_ask(owner, &d) == 0;
}

#endif
