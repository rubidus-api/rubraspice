/* Platform-free L3 logic: descriptor/box validation, arena planning/binding, refcounted window
 * lifetime, wheel accumulator, and popup auto-fit sizing (RFC-0003). No <windows.h>, no CRT. */
#ifndef SLIT_GUI_WIN_CORE_H
#define SLIT_GUI_WIN_CORE_H
#include "panel.h"

enum { SLIT__K_PANEL = 0, SLIT__K_POPUP = 1, SLIT__K_OVERLAY = 2, SLIT__K_CHILD = 3 };
enum { SLIT__WF_UNICODE_GLYPHS = 1, SLIT__WF_UNOWNED = 2, SLIT__WF_COMPACT = 4, SLIT__WF_TOUCH = 8,
       SLIT__WF_QUIT_ON_CLOSE = 16, SLIT__WF_NO_WRAP = 32, SLIT__WF_FOCUSABLE = 64,
       SLIT__WF_TIGHT = 128, SLIT__WF_HIDDEN = 256, SLIT__WF_INLINE_EDIT = 512,
       SLIT__WF_DOCKED_EDIT = 1024 };

#define SLIT__WIN_FLAGS_MASK  0x7FFu
#define SLIT__BOX_FLAGS_MASK  0x3FFFu
#define SLIT__MAX_FONT_DIP    256
#define SLIT__MAX_DIM_DIP     16384
#define SLIT__MAX_BOXES       65536
#define SLIT__MAX_TEXT_UNITS  (1 << 20)
#define SLIT__MAX_EDIT_LINES  256

typedef struct {
    int kind, has_describe, has_owner;
    unsigned flags;
    int font_dip, width_dip, height_dip;
    int max_boxes, text_units;
    int edit_lines, multi_lines;
} slit__desc_spec;

typedef struct {
    size_t total_bytes;
    int max_boxes, text_cap, frag_cap, label_cap;
} slit__win_arena_plan;

typedef struct {
    int refs, attached, destroyed;
} slit__life;

/* Validates descriptor fields and applies defaults. Returns 0 on success, -1 on invalid arg. */
int slit__desc_normalize(const slit__desc_spec *in, slit__desc_spec *out);

/* Computes 8-byte-aligned single-block byte total and sub-capacities for win_sz + panel arrays. */
int slit__win_arena_calc(size_t win_sz, int max_boxes, int text_units, slit__win_arena_plan *out);

/* Binds the window struct at offset 0 and all panel arrays via L0 slit__arena. Returns window base. */
void *slit__win_arena_bind(slit__arena *a, size_t win_sz, const slit__win_arena_plan *pl,
                           slit__panel *p, wchar_t **text_out);

/* Validates slit_gui_box semantics (behaviour, PICK form, style enum, flags, bounds, EDIT buf). */
int slit__box_validate(int behaviour, int form, int style, unsigned flags,
                       int min_v, int max_v, int has_choices, int has_buf,
                       int cap, int width);

/* Commits an active EDIT box if a rebuild removed it from p->box[]. Returns 1 if e is populated. */
int slit__edit_commit_if_gone(const slit__panel *p, const slit__box *was, int was_open,
                              const slit__port *port, slit__event *e);

/* Reference-counted window lifetime (prevents CreateWindowExW double-free and callback UAF). */
void slit__life_init(slit__life *l);
void slit__life_attach(slit__life *l);
void slit__life_retain(slit__life *l);
void slit__life_detach(slit__life *l);
int  slit__life_release(slit__life *l);
int  slit__life_alive(const slit__life *l);

/* Accumulates fractional touchpad wheel deltas into whole unit notches without overflow. */
int slit__wheel_step(int *acc, int delta, int unit);

/* Computes auto-fit client pixel size for POPUP/OVERLAY within monitor work bounds. */
void slit__popup_fit_size(const slit__panel *p, int width_dip, int height_dip, int dpi,
                          int work_w, int work_h, int *cw_out, int *ch_out);

#endif
