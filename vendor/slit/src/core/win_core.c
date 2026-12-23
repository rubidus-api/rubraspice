/* Platform-free L3 logic (RFC-0003). No <windows.h>, no C runtime. */
#include "win_core.h"

static size_t align8_sz(size_t n) {
    return n > ~(size_t)7 ? n : (n + 7u) & ~(size_t)7u;
}

int slit__desc_normalize(const slit__desc_spec *in, slit__desc_spec *out) {
    if (!in || !out || !in->has_describe) return -1;
    if (in->kind < SLIT__K_PANEL || in->kind > SLIT__K_CHILD) return -1;
    if (in->flags & ~SLIT__WIN_FLAGS_MASK) return -1;
    if ((in->flags & (SLIT__WF_COMPACT | SLIT__WF_TOUCH)) == (SLIT__WF_COMPACT | SLIT__WF_TOUCH)) return -1;
    if (in->kind == SLIT__K_CHILD && (!in->has_owner || (in->flags & SLIT__WF_UNOWNED))) return -1;
    if (in->kind == SLIT__K_OVERLAY && (in->flags & SLIT__WF_FOCUSABLE)) return -1;
    if ((in->kind == SLIT__K_POPUP || in->kind == SLIT__K_OVERLAY) && !in->has_owner && !(in->flags & SLIT__WF_UNOWNED)) return -1;
    if (in->font_dip < 0 || in->font_dip > SLIT__MAX_FONT_DIP) return -1;
    if (in->width_dip < 0 || in->width_dip > SLIT__MAX_DIM_DIP) return -1;
    if (in->height_dip < 0 || in->height_dip > SLIT__MAX_DIM_DIP) return -1;
    if (in->max_boxes < 0 || in->max_boxes > SLIT__MAX_BOXES) return -1;
    if (in->text_units < 0 || in->text_units > SLIT__MAX_TEXT_UNITS) return -1;
    if (in->edit_lines < 0 || in->edit_lines > SLIT__MAX_EDIT_LINES) return -1;
    if (in->multi_lines < 0 || in->multi_lines > SLIT__MAX_EDIT_LINES) return -1;

    slit__desc_spec d = *in;
    if (d.kind == SLIT__K_PANEL) {
        if (!d.width_dip) d.width_dip = 360;
        if (!d.height_dip) d.height_dip = 240;
        if (!d.edit_lines && !d.multi_lines) { d.edit_lines = 1; d.multi_lines = 6; }
    }
    if (!d.font_dip) d.font_dip = 12;
    if (!d.max_boxes) d.max_boxes = 128;
    if (!d.text_units) d.text_units = 4096;
    *out = d;
    return 0;
}

int slit__win_arena_calc(size_t win_sz, int max_boxes, int text_units, slit__win_arena_plan *out) {
    if (!out || win_sz == 0 || win_sz > 65536u) return -1;
    if (max_boxes <= 0 || max_boxes > SLIT__MAX_BOXES) return -1;
    if (text_units <= 0 || text_units > SLIT__MAX_TEXT_UNITS) return -1;

    size_t nb = (size_t)max_boxes;
    size_t tu = (size_t)text_units;
    size_t lcap = tu + 32u * nb;
    size_t fcap = 4u * nb;

    size_t total = align8_sz(win_sz);
    total += align8_sz(nb * sizeof(slit__box));
    total += align8_sz(nb * sizeof(slit__item));
    total += align8_sz(fcap * sizeof(slit__frag));
    total += align8_sz(lcap * sizeof(wchar_t));
    total += align8_sz(tu * sizeof(wchar_t));

    out->total_bytes = total;
    out->max_boxes = max_boxes;
    out->text_cap = text_units;
    out->frag_cap = (int)fcap;
    out->label_cap = (int)lcap;
    return 0;
}

void *slit__win_arena_bind(slit__arena *a, size_t win_sz, const slit__win_arena_plan *pl,
                           slit__panel *p, wchar_t **text_out) {
    if (!a || !pl || !p || !text_out || win_sz == 0) return NULL;
    void *win = slit__arena_items(a, win_sz);
    size_t nb = (size_t)pl->max_boxes;
    slit__box *box = slit__arena_items(a, nb * sizeof(slit__box));
    slit__item *items = slit__arena_items(a, nb * sizeof(slit__item));
    slit__frag *frags = slit__arena_items(a, (size_t)pl->frag_cap * sizeof(slit__frag));
    wchar_t *labels = slit__arena_items(a, (size_t)pl->label_cap * sizeof(wchar_t));
    wchar_t *text = slit__arena_items(a, (size_t)pl->text_cap * sizeof(wchar_t));
    if (!win || !box || !items || !frags || !labels || !text) return NULL;

    p->box = box;
    p->items = items;
    p->frags = frags;
    p->frag_cap = pl->frag_cap;
    p->labels = labels;
    p->label_cap = pl->label_cap;
    *text_out = text;
    return win;
}

int slit__box_validate(int behaviour, int form, int style, unsigned flags,
                       int min_v, int max_v, int has_choices, int has_buf,
                       int cap, int width) {
    if (behaviour < SLIT__B_NONE || behaviour > SLIT__B_KEYS) return -1;
    int base_style = style & ~SLIT__S_BOLD;
    if (base_style < SLIT__S_NORMAL || base_style > SLIT__S_WARN) return -1;
    if (flags & ~SLIT__BOX_FLAGS_MASK) return -1;
    unsigned al = flags & (SLIT__BF_ALIGN_LEFT | SLIT__BF_ALIGN_CENTER | SLIT__BF_ALIGN_RIGHT);
    if (al && (al & (al - 1u))) return -1;
    if (behaviour == SLIT__B_PICK) {
        if (form < SLIT__PICK_RADIO || form > SLIT__PICK_TAB) return -1;
        if (form == SLIT__PICK_CHOICE && (min_v > max_v || !has_choices)) return -1;
    }
    if (behaviour == SLIT__B_RANGE && min_v > max_v) return -1;
    if (behaviour == SLIT__B_EDIT && (cap < 0 || (cap > 0 && !has_buf))) return -1;
    if ((flags & (SLIT__BF_MULTILINE | SLIT__BF_EDIT_MASKED)) == (SLIT__BF_MULTILINE | SLIT__BF_EDIT_MASKED)) return -1;
    if (behaviour == SLIT__B_KEYS && (cap < 1 || !has_buf)) return -1;
    if (width < 0) return -1;
    return 0;
}

int slit__edit_commit_if_gone(const slit__panel *p, const slit__box *was, int was_open,
                              const slit__port *port, slit__event *e) {
    if (!e) return 0;
    *e = (slit__event){ 0, 0, 0, 0, 0 };
    if (!was_open || !p || !was) return 0;
    for (int i = 0; i < p->n; i++) {
        if (p->box[i].behaviour == SLIT__B_EDIT && p->box[i].id == was->id && p->box[i].index == was->index)
            return 0;
    }
    if (was->buf && was->cap > 0 && port && port->edit_text) {
        port->edit_text(port->ctx, was->buf, was->cap);
        *e = (slit__event){ SLIT__B_EDIT, was->id, was->index, 0, was->buf };
        return 1;
    }
    return 0;
}

void slit__life_init(slit__life *l) {
    l->refs = 1;
    l->attached = 0;
    l->destroyed = 0;
}
void slit__life_attach(slit__life *l) {
    if (!l->attached && !l->destroyed) { l->attached = 1; l->refs++; }
}
void slit__life_retain(slit__life *l) { l->refs++; }
void slit__life_detach(slit__life *l) {
    l->destroyed = 1;
    if (l->attached) { l->attached = 0; l->refs--; }
}
int slit__life_release(slit__life *l) { return --l->refs == 0; }
int slit__life_alive(const slit__life *l) { return !l->destroyed && l->attached; }

int slit__wheel_step(int *acc, int delta, int unit) {
    if (!acc || unit <= 0) return 0;
    long long sum = (long long)*acc + (long long)delta;
    long long lim = (long long)unit * 100000LL;
    if (sum > lim) sum = lim;
    if (sum < -lim) sum = -lim;
    int total = (int)sum;
    int notches = total / unit;
    *acc = total - notches * unit;
    return notches;
}

void slit__popup_fit_size(const slit__panel *p, int width_dip, int height_dip, int dpi,
                          int work_w, int work_h, int *cw_out, int *ch_out) {
    int mw = width_dip > 0 ? slit__px(width_dip, dpi) : slit__px(360, dpi);
    if (work_w > 0 && mw > work_w) mw = work_w;
    int mh = height_dip > 0 ? slit__px(height_dip, dpi) : work_h;
    if (mh <= 0) mh = slit__px(240, dpi);

    int cw = mw;
    if (width_dip <= 0 && p) {
        int right = 0;
        for (int i = 0; i < p->nfrag; i++) if (p->frags[i].r.r > right) right = p->frags[i].r.r;
        right += 2 * p->pad_x;
        if (p->has_bar) right += p->bar_w;
        cw = right < p->m.line_h ? p->m.line_h : right > mw ? mw : right;
    }
    int ch = mh;
    if (height_dip <= 0 && p) {
        int lines = p->lines > 0 ? p->lines : 1;
        ch = lines * p->m.line_h + 2 * p->pad_y + (p->edit_area.b - p->edit_area.t);
        if (p->has_hbar) ch += p->bar_w;
        if (ch < p->m.line_h) ch = p->m.line_h;
        if (work_h > 0 && ch > work_h) ch = work_h;
    }
    *cw_out = cw;
    *ch_out = ch;
}
