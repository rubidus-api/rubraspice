/* L2 panel: layout, paint and the router over boxes (RFC-0002, RFC-0001 D3, D6, D7). */
#include "panel.h"

static int clamp_i(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static const slit__box *edit_label_box(const slit__panel *p, int b) {
    if (b > 0 && p->box[b - 1].kind == SLIT__BOX && p->box[b - 1].behaviour == SLIT__B_NONE && p->box[b - 1].text)
        return &p->box[b - 1];
    return 0;
}
static void clear_pick_group(slit__panel *p, int form, int group) {
    for (int i = 0; i < p->n; i++)
        if (p->box[i].behaviour == SLIT__B_PICK && p->box[i].form == form && p->box[i].group == group)
            p->box[i].value = 0;
}
static void fill_r(const slit__port *port, int l, int t, int r, int b, unsigned rgb) {
    slit__rect q = { l, t, r, b };
    port->fill(port->ctx, q, rgb);
}
static void text_r(const slit__port *port, int l, int t, int r, int b,
                   const wchar_t *s, int n, int font, unsigned rgb, unsigned flags) {
    slit__rect q = { l, t, r, b };
    port->text(port->ctx, q, s, n, font, rgb, flags);
}

static void clear_edit_chrome(slit__panel *p) {
    slit__rect z = { 0, 0, 0, 0 };
    p->edit_hdr = p->edit_ok = p->edit_cancel = p->edit_grip = z;
    p->edit_btn_hover = p->edit_btn_press = 0;
}
static void reset_edit_state(slit__panel *p) {
    slit__rect z = { 0, 0, 0, 0 };
    p->edit_custom = p->edit_dock_h = p->edit_drag_mode = 0;
    p->edit_user = z;
    clear_edit_chrome(p);
}

void slit__panel_init(slit__panel *p) {
    slit__rect z = { 0, 0, 0, 0 };
    p->top = p->visible = p->has_bar = p->has_hbar = p->nfrag = p->lines = 0;
    p->scroll_x = p->content_w = p->view_w = 0;
    p->edit_box = p->edit_drag_start = z;
    p->focus = p->editing = p->capturing = p->keys_live = p->hover = p->pressed = -1;
    p->fid = p->findex = p->eid = p->eindex = p->cid = p->cindex = 0;
    p->cap_pending_mod = 0; p->cap_text[0] = 0;
    p->edit_drag_x = p->edit_drag_y = p->drag = p->drag_off = p->press_inside = p->show_keys = 0;
    p->hover_sb = p->hover_hsb = p->press_sb = p->press_hsb = SLIT__HIT_NONE;
    reset_edit_state(p);
}

void slit__panel_metrics(slit__panel *p, int text_h, int cell, int dpi, int touch) {
    int lh = text_h + slit__px(6, dpi);
    p->m.pad = slit__px(6, dpi);
    p->m.cell = cell;
    p->m.tab = (!p->tight && cell > 0) ? 4 * cell : 0;
    if (touch) {
        int min_lh = slit__px(26, dpi);
        p->m.line_h = lh < min_lh ? min_lh : lh;
        p->m.gap = slit__px(6, dpi);
        p->bar_w = p->arrow_h = slit__px(22, dpi);
        p->min_thumb = slit__px(18, dpi);
        p->pad_x = slit__px(10, dpi);
        p->pad_y = slit__px(8, dpi);
    } else {
        p->m.line_h = lh;
        p->m.gap = slit__px(4, dpi);
        p->bar_w = p->arrow_h = slit__px(16, dpi);
        p->min_thumb = slit__px(12, dpi);
        p->pad_x = slit__px(6, dpi);
        p->pad_y = slit__px(4, dpi);
    }
    p->ring = slit__border_px(2, dpi);
}

/* By identity, among boxes with a behaviour: plain text shares id 0 and is never matched. */
static int find(const slit__panel *p, int id, int index) {
    for (int i = 0; i < p->n; i++)
        if (p->box[i].kind == SLIT__BOX && p->box[i].behaviour != SLIT__B_NONE && p->box[i].id == id && p->box[i].index == index) return i;
    return -1;
}
static void set_focus(slit__panel *p, int b) {
    p->focus = b;
    if (b >= 0) { p->fid = p->box[b].id; p->findex = p->box[b].index; }
}
static int next_focus(const slit__panel *p, int b, int d) {
    for (int k = 1; k <= p->n; k++) {
        int i = ((b + d * k) % p->n + p->n) % p->n;
        if (slit__box_focusable(&p->box[i])) return i;
    }
    return -1;
}
static void bar(slit__panel *p) {
    p->top = slit__scroll_clamp(p->top, p->lines, p->visible);
    p->scroll_x = slit__scroll_clamp(p->scroll_x, p->content_w, p->view_w);
    int nv = p->bar_w > 0 && p->visible > 0 && p->lines > p->visible;
    int nh = p->bar_w > 0 && p->view_w > 0 && p->content_w > p->view_w;
    slit__rect vr = p->content, hr = p->content;
    if (nh) vr.b -= p->bar_w;
    if (nv) hr.r -= p->bar_w;
    p->has_bar = (nv && vr.b > vr.t) ? slit__scrollbar_layout(vr, p->bar_w, p->arrow_h, p->min_thumb, p->lines, p->visible, p->top, &p->sb) : 0;
    p->has_hbar = (nh && hr.r > hr.l) ? slit__hscrollbar_layout(hr, p->bar_w, p->arrow_h, p->min_thumb, p->content_w, p->view_w, p->scroll_x, &p->hsb) : 0;
}

static int is_inline_edit(const slit__panel *p, int b) {
    if (!p || b < 0 || b >= p->n) return 0;
    if (p->box[b].flags & SLIT__BF_EDIT_INLINE) return 1;
    if (p->edit_lines <= 0) return 1;
    if (p->docked_edit || (p->box[b].flags & SLIT__BF_EDIT_DOCKED)) return 0;
    return 1;
}
static unsigned edit_flags_of(const slit__box *b) {
    return ((b->flags & SLIT__BF_MULTILINE) ? SLIT__EDIT_MULTILINE : 0u) |
           ((b->flags & SLIT__BF_EDIT_NOWRAP) ? SLIT__EDIT_NOWRAP : 0u) |
           ((b->flags & SLIT__BF_EDIT_MASKED) ? SLIT__EDIT_MASKED : 0u);
}
static int edit_vpad(const slit__panel *p) { return p->ring > 0 ? p->ring : 2; }

static int wlen(const wchar_t *s);

static slit__rect layout_edit_hdr(slit__panel *p, slit__rect inner, int hdr_h) {
    p->edit_hdr = (slit__rect){ inner.l, inner.t, inner.r, inner.t + hdr_h };
    int bw_btn = hdr_h + 4;
    if (bw_btn > (inner.r - inner.l) / 3) bw_btn = (inner.r - inner.l) / 3;
    if (bw_btn >= 12) {
        p->edit_cancel = (slit__rect){ inner.r - bw_btn, inner.t, inner.r, inner.t + hdr_h };
        if (inner.r - inner.l >= 2 * bw_btn + 24)
            p->edit_ok = (slit__rect){ p->edit_cancel.l - bw_btn - 2, inner.t, p->edit_cancel.l - 2, inner.t + hdr_h };
    }
    return (slit__rect){ inner.l, p->edit_hdr.b + 1, inner.r, inner.b };
}

/* Native EDIT box placement & multiline move/resize/close chrome. */
static slit__rect compute_edit_rects(slit__panel *p, const slit__port *port, slit__rect *outer_out) {
    int b = p->editing, vp = edit_vpad(p);
    int multi = (b >= 0 && (p->box[b].flags & SLIT__BF_MULTILINE) != 0);
    int inl = is_inline_edit(p, b);
    int hdr_h = p->m.line_h > 0 ? p->m.line_h : 22;
    slit__rect z = { 0, 0, 0, 0 }, outer = p->edit_area, r;
    p->edit_hdr = z; p->edit_ok = z; p->edit_cancel = z; p->edit_grip = z;
    if (inl) {
        if (multi) {
            slit__rect bounds = { p->content.l, p->content.t,
                                  p->has_bar ? p->sb.bar.l : p->content.r,
                                  p->has_hbar ? p->hsb.bar.t : p->content.b };
            int bw = bounds.r - bounds.l, bh = bounds.b - bounds.t;
            if (bw <= 0 || bh <= 0) {
                outer = z; r = z;
                if (outer_out) *outer_out = outer;
                return r;
            }
            int min_w = clamp_i((p->m.cell > 0 ? p->m.cell : 8) * 12, 120, bw);
            int min_h = 3 * hdr_h > bh ? bh : 3 * hdr_h;
            if (p->edit_custom) outer = p->edit_user;
            else {
                int mh = (p->multi_lines > 1 ? p->multi_lines : 6) * hdr_h;
                slit__rect br;
                if (slit__panel_box_rect(p, b, &br)) {
                    outer.l = br.l < bounds.l ? bounds.l : br.l;
                    outer.r = (p->box[b].width > 0 && br.r - br.l >= 80) ? br.r : bounds.r;
                    if (outer.r > bounds.r) outer.r = bounds.r;
                    if (outer.r - outer.l < min_w) outer.r = outer.l + min_w;
                    outer.t = br.t; outer.b = outer.t + mh;
                } else outer = (slit__rect){ bounds.l, bounds.t, bounds.r, bounds.t + mh };
            }
            int ow = clamp_i(outer.r - outer.l, min_w, bw), oh = clamp_i(outer.b - outer.t, min_h, bh);
            outer.l = clamp_i(outer.l, bounds.l, bounds.r - ow);
            outer.t = clamp_i(outer.t, bounds.t, bounds.b - oh);
            outer.r = outer.l + ow; outer.b = outer.t + oh;
            if (p->edit_custom) p->edit_user = outer;
            slit__rect inner = { outer.l + vp, outer.t + vp, outer.r - vp, outer.b - vp };
            if (inner.b - inner.t >= 2 * hdr_h) {
                r = layout_edit_hdr(p, inner, hdr_h);
                int gh = (inner.b - r.t > 10 + hdr_h) ? 10 : 6;
                if (inner.b - r.t > gh + 8) {
                    p->edit_grip = (slit__rect){ inner.r - 14 < inner.l ? inner.l : inner.r - 14, inner.b - gh, inner.r, inner.b };
                    r.r -= 3; r.b -= gh;
                }
            } else r = inner;
        } else {
            slit__rect br;
            if (slit__panel_box_rect(p, b, &br)) {
                int hp = vp + 2 > (br.r - br.l) / 4 ? (br.r - br.l) / 4 : vp + 2;
                outer = br;
                r = (slit__rect){ outer.l + hp, outer.t + vp, outer.r - hp, outer.b - vp };
            } else { outer = z; r = z; }
        }
    } else if (multi) {
        slit__rect inner = { outer.l + vp, outer.t + vp, outer.r - vp, outer.b - vp };
        if (inner.b - inner.t >= 2 * hdr_h) r = layout_edit_hdr(p, inner, hdr_h);
        else {
            r = (slit__rect){ outer.l + p->m.pad, outer.t + vp, outer.r - p->m.pad, outer.b - vp };
            const slit__box *lb = edit_label_box(p, b);
            if (lb) r.l += port->measure(port->ctx, lb->text, lb->len, SLIT__FONT_NORMAL, 0) + p->m.gap;
        }
    } else {
        const slit__box *lb = edit_label_box(p, b);
        if (lb) {
            int lbl_w = port->measure(port->ctx, lb->text, lb->len, SLIT__FONT_BOLD, 0);
            int min_in = outer.r - outer.l >= 80 ? 40 : (outer.r - outer.l) / 2;
            outer.l = clamp_i(outer.l + p->m.pad + lbl_w + p->m.gap, outer.l, outer.r - min_in);
        }
        int hp = p->m.pad > vp + 1 ? p->m.pad : vp + 1;
        r = (slit__rect){ outer.l + hp, outer.t + vp, outer.r - hp, outer.b - vp };
    }
    if (r.r < r.l) r.l = r.r = (outer.l + outer.r) / 2;
    if (r.b < r.t) r.t = r.b = (outer.t + outer.b) / 2;
    if (outer_out) *outer_out = outer;
    return r;
}
static void areas(slit__panel *p) {
    int multi = p->editing >= 0 && !is_inline_edit(p, p->editing) && (p->box[p->editing].flags & SLIT__BF_MULTILINE);
    int vh = p->view.b - p->view.t;
    int h = (multi && p->multi_lines > p->edit_lines ? p->multi_lines : p->edit_lines) * p->m.line_h;
    if (multi && p->edit_dock_h > 0) {
        int min_h = 2 * p->m.line_h, max_h = vh - p->m.line_h;
        h = clamp_i(p->edit_dock_h, min_h, max_h < min_h ? vh : max_h);
    }
    h = clamp_i(h, 0, vh);
    int cl = p->view.l + p->pad_x, ct = p->view.t + p->pad_y;
    int cr = p->view.r - p->pad_x, cb = (p->view.b - h) - p->pad_y;
    if (cr < cl) cl = cr = (p->view.l + p->view.r) / 2;
    if (cb < ct) cb = ct;
    p->content = (slit__rect){ cl, ct, cr, cb };
    p->edit_area = (slit__rect){ p->view.l, p->view.b - h, p->view.r, p->view.b };
    p->visible = p->m.line_h > 0 ? (p->content.b - p->content.t) / p->m.line_h : 0;
}

static int wlen(const wchar_t *s) { int n = 0; while (s && s[n]) n++; return n; }

static int max_glyph_w(const slit__port *port, int unicode, int g1, int g2, int font, int *same) {
    const wchar_t *s1 = slit__glyph(unicode, g1), *s2 = slit__glyph(unicode, g2);
    int w1 = port->measure(port->ctx, s1, wlen(s1), font, 0);
    int w2 = port->measure(port->ctx, s2, wlen(s2), font, 0);
    if (same) *same = (w1 == w2);
    return w1 > w2 ? w1 : w2;
}

static int int_chars(int v) {
    int n = v < 0 ? 1 : 0; unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
    do { n++; u /= 10; } while (u);
    return n;
}

static int glyph_label_w(const slit__panel *p, const slit__port *port, const slit__box *b, int font, int g1, int g2) {
    int gw = max_glyph_w(port, p->unicode, g1, g2, font, 0);
    int tw = (b->text && b->len > 0)
           ? port->measure(port->ctx, L" ", 1, font, 0) + port->measure(port->ctx, b->text, b->len, font, 0) : 0;
    return gw + tw + 2 * p->m.pad;
}

static int box_presize(const slit__panel *p, const slit__port *port, const slit__box *b, const slit__item *it) {
    int font = it->font;
    switch (b->behaviour) {
    case SLIT__B_TOGGLE: return glyph_label_w(p, port, b, font, SLIT__G_ON, SLIT__G_OFF);
    case SLIT__B_PICK:
        if (b->form == SLIT__PICK_RADIO) return glyph_label_w(p, port, b, font, SLIT__G_RADIO_ON, SLIT__G_RADIO_OFF);
        if (b->form == SLIT__PICK_CHOICE && b->choices && b->max >= b->min) {
            const wchar_t *gp = slit__glyph(p->unicode, SLIT__G_PREV), *gn = slit__glyph(p->unicode, SLIT__G_NEXT);
            int pw = port->measure(port->ctx, gp, wlen(gp), font, 0) + port->measure(port->ctx, gn, wlen(gn), font, 0), mc = 0;
            unsigned count = (unsigned)b->max - (unsigned)b->min;
            if (count > 4096u) count = 4096u;
            for (unsigned k = 0; k <= count; k++) {
                int cw = b->choices[k] ? port->measure(port->ctx, b->choices[k], wlen(b->choices[k]), font, 0) : 0;
                if (cw > mc) mc = cw;
            }
            return pw + mc + 2 * p->m.pad;
        }
        return 0;
    case SLIT__B_RANGE: {
        int cg = max_glyph_w(port, p->unicode, SLIT__G_FULL, SLIT__G_EMPTY, font, 0);
        int sw = port->measure(port->ctx, L" ", 1, font, 0), dw = 0;
        for (wchar_t d = L'0'; d <= L'9'; d++) {
            int w = port->measure(port->ctx, &d, 1, font, 0);
            if (w > dw) dw = w;
        }
        int nmin = int_chars(b->min), nmax = int_chars(b->max);
        int nw = (nmin > nmax ? nmin : nmax) * dw;
        if (b->min < 0 || b->max < 0) {
            int mw = port->measure(port->ctx, L"-", 1, font, 0);
            if (mw > dw) nw += mw - dw;
        }
        return 10 * cg + sw + nw + 2 * p->m.pad;
    }
    case SLIT__B_EDIT: case SLIT__B_KEYS: case SLIT__B_METER: case SLIT__B_CAPTURE:
        if (p->m.cell > 0) {
            int cur = port->measure(port->ctx, it->text, it->len, font, 0);
            int mc = (b->behaviour == SLIT__B_METER || b->behaviour == SLIT__B_CAPTURE) ? 12
                   : (b->cap > 1 ? (b->cap - 1 < 12 ? b->cap - 1 : 12) : 8);
            int min_w = mc * p->m.cell;
            return (cur > min_w ? cur : min_w) + 2 * p->m.pad;
        }
        return 0;
    }
    return 0;
}

static int reflow(slit__panel *p, const slit__port *port) {
    areas(p);
    int full_w = p->content.r - p->content.l; if (full_w < 0) full_w = 0;
    int full_h = p->content.b - p->content.t; if (full_h < 0) full_h = 0;
    int need_v = 0, need_h = 0, vw = full_w, max_r = 0;

    for (int pass = 0; pass < 3; pass++) {
        vw = full_w - (need_v ? p->bar_w : 0); if (vw < 0) vw = 0;
        int vh = full_h - (need_h ? p->bar_w : 0); if (vh < 0) vh = 0;
        p->visible = p->m.line_h > 0 ? vh / p->m.line_h : 0;
        for (int i = 0; i < p->n; i++) {
            const slit__box *b = &p->box[i];
            slit__item *it = &p->items[i];
            it->width = b->width;
            if (b->kind != SLIT__BOX || b->width > 0) continue;
            int pw = box_presize(p, port, b, it);
            if (pw <= 0) continue;
            if (!p->tight) pw = slit__align_up(pw, p->m.cell);
            if (!p->no_wrap && vw > 0 && pw > vw) pw = vw;
            it->width = pw;
        }
        p->m.width = vw;
        slit__flow_metrics fm = p->m;
        if (p->tight) { fm.cell = 0; fm.tab = 0; }
        p->nfrag = slit__flow_ex(port, p->items, p->n, &fm, p->no_wrap, p->frags, p->frag_cap, &p->lines);
        if (p->nfrag < 0) { p->nfrag = 0; p->lines = 0; p->content_w = 0; p->view_w = vw; return -1; }
        max_r = 0;
        for (int i = 0; i < p->nfrag; i++) if (p->frags[i].r.r > max_r) max_r = p->frags[i].r.r;
        int next_v = p->bar_w > 0 && p->visible > 0 && p->lines > p->visible;
        int next_h = p->bar_w > 0 && vw > 0 && max_r > vw;
        if (next_v <= need_v && next_h <= need_h) break;
        need_v |= next_v;
        need_h |= next_h;
    }
    p->view_w = vw;
    p->content_w = max_r;
    bar(p);
    return 0;
}

static unsigned char fold_key(wchar_t c) {
    if (c >= L'0' && c <= L'9') return (unsigned char)c;
    if (c >= L'A' && c <= L'Z') return (unsigned char)c;
    if (c >= L'a' && c <= L'z') return (unsigned char)(c - L'a' + L'A');
    return 0;
}
static int key_taken(unsigned unum, unsigned ualpha, unsigned char k) {
    if (k >= '0' && k <= '9') return (unum & (1u << (k - '0'))) != 0;
    if (k >= 'A' && k <= 'Z') return (ualpha & (1u << (k - 'A'))) != 0;
    return 1;
}
static void key_mark(unsigned *unum, unsigned *ualpha, unsigned char k) {
    if (k >= '0' && k <= '9') *unum |= 1u << (k - '0');
    else if (k >= 'A' && k <= 'Z') *ualpha |= 1u << (k - 'A');
}
static int box_uses_text_mnemonics(const slit__box *b) {
    if (!slit__box_focusable(b) || !b->text || b->len <= 0) return 0;
    if (b->behaviour == SLIT__B_PRESS || b->behaviour == SLIT__B_TOGGLE) return 1;
    return b->behaviour == SLIT__B_PICK && b->form != SLIT__PICK_CHOICE;
}

static void assign_access_keys(slit__panel *p) {
    static const char auto_keys[] = "1234567890ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    unsigned used_num = 0, used_alpha = 0;
    for (int i = 0; i < p->n; i++) {
        const slit__box *b = &p->box[i];
        slit__item *it = &p->items[i];
        if (!box_uses_text_mnemonics(b)) continue;
        int has_esc = 0, has_single = 0;
        for (int j = 0; j + 1 < b->len; j++) {
            if (b->text[j] != L'&') continue;
            if (b->text[j + 1] == L'&') { has_esc = 1; j++; continue; }
            unsigned char k = fold_key(b->text[j + 1]);
            if (k) {
                has_single = 1;
                if (!it->key && !key_taken(used_num, used_alpha, k)) {
                    it->key = k; it->key_explicit = 1;
                    key_mark(&used_num, &used_alpha, k);
                }
            }
        }
        if (!it->key_explicit && (has_esc || has_single)) it->key_explicit = 2;
    }
    int ak = 0;
    for (int i = 0; i < p->n; i++) {
        if (!slit__box_focusable(&p->box[i]) || p->items[i].key) continue;
        while (auto_keys[ak] && key_taken(used_num, used_alpha, (unsigned char)auto_keys[ak])) ak++;
        if (!auto_keys[ak]) break;
        p->items[i].key = (unsigned char)auto_keys[ak];
        key_mark(&used_num, &used_alpha, (unsigned char)auto_keys[ak++]);
    }
}

int slit__panel_layout(slit__panel *p, const slit__port *port, slit__rect view) {
    p->view = view;
    if (p->capturing >= 0) {
        int c = find(p, p->cid, p->cindex);
        if (c < 0 || p->box[c].behaviour != SLIT__B_CAPTURE || (p->box[c].flags & SLIT__BF_DISABLED))
            slit__panel_capture_cancel(p);
        else
            p->capturing = c;
    }
    int used = 0;
    p->keys_live = -1;
    for (int i = 0; i < p->n; i++) {
        const slit__box *b = &p->box[i];
        slit__item *it = &p->items[i];
        if (p->keys_live < 0 && b->kind == SLIT__BOX && b->behaviour == SLIT__B_KEYS && !(b->flags & SLIT__BF_DISABLED))
            p->keys_live = i;                    /* the KEYS box that takes fed keys */
        *it = (slit__item){ 0, 0, b->width, b->kind, 0, 0, 0 };
        if (b->kind != SLIT__BOX) continue;
        int k = (b->behaviour == SLIT__B_CAPTURE && p->cap_ops && p->cap_ops->label)
              ? p->cap_ops->label(b, p->capturing == i, p->labels + used, p->label_cap - used)
              : slit__box_label(b, p->unicode, p->labels + used, p->label_cap - used);
        if (k < 0) { p->nfrag = 0; p->lines = 0; return -1; }
        it->text = p->labels + used; it->len = k;
        it->font = (unsigned char)slit__box_paint(b, 0, p->look).font;
        used += k + 1;
    }
    assign_access_keys(p);
    if (p->editing >= 0) {                       /* the edited box survives a rebuild by identity */
        p->editing = find(p, p->eid, p->eindex);
        if (p->editing < 0 && port->edit_close) port->edit_close(port->ctx);
    }
    if (reflow(p, port) < 0) return -1;
    if (p->hover >= p->n || (p->hover >= 0 && !slit__box_focusable(&p->box[p->hover]))) p->hover = -1;
    if (p->pressed >= p->n || (p->pressed >= 0 && !slit__box_focusable(&p->box[p->pressed]))) {
        p->pressed = -1; p->press_inside = 0; if (p->drag == 3) p->drag = 0;
    }
    if (p->editing >= 0 || p->capturing >= 0) p->show_keys = 0;
    int f = p->focus >= 0 ? find(p, p->fid, p->findex) : -1;
    if (f >= 0 && !slit__box_focusable(&p->box[f])) f = next_focus(p, f, 1);   /* now disabled: move on */
    if (f < 0) f = next_focus(p, (p->focus >= 0 ? (p->focus < p->n ? p->focus : p->n) : 0) - 1, 1);
    set_focus(p, f);
    if (p->editing >= 0 && port->edit_open) {     /* move/restyle it; the text typed so far stays */
        slit__rect er = compute_edit_rects(p, port, &p->edit_box);
        port->edit_open(port->ctx, er, 0, 0, edit_flags_of(&p->box[p->editing]));
    } else {
        p->edit_box = (slit__rect){ 0, 0, 0, 0 };
        clear_edit_chrome(p);
    }
    return 0;
}

static slit__rect on_screen(const slit__panel *p, slit__rect r) {
    int dx = p->content.l - p->scroll_x;
    int dy = p->content.t - p->top * p->m.line_h;
    return (slit__rect){ r.l + dx, r.t + dy, r.r + dx, r.b + dy };
}
static void ring(const slit__port *port, slit__rect r, int w, unsigned rgb) {
    fill_r(port, r.l,     r.t,     r.r,     r.t + w, rgb);
    fill_r(port, r.l,     r.b - w, r.r,     r.b,     rgb);
    fill_r(port, r.l,     r.t + w, r.l + w, r.b - w, rgb);
    fill_r(port, r.r - w, r.t + w, r.r,     r.b - w, rgb);
}

/* Draws a geometric triangle centered in r: dir 0=up, 1=down, 2=left, 3=right. */
static void draw_arrow(const slit__port *port, slit__rect r, int dir, unsigned rgb) {
    int rw = r.r - r.l, rh = r.b - r.t;
    int h = clamp_i((rw < rh ? rw : rh) / 4, 3, 7);
    int need_w = dir < 2 ? 2 * h - 1 : h, need_h = dir < 2 ? h : 2 * h - 1;
    if (rw < need_w || rh < need_h) return;
    if (dir < 2) {
        int cx = (r.l + r.r) / 2, top = r.t + (rh - h) / 2;
        for (int row = 0; row < h; row++) {
            int span = dir == 0 ? row : (h - 1 - row);
            fill_r(port, cx - span, top + row, cx + span + 1, top + row + 1, rgb);
        }
    } else {
        int cy = (r.t + r.b) / 2, left = r.l + (rw - h) / 2;
        for (int col = 0; col < h; col++) {
            int span = dir == 2 ? col : (h - 1 - col);
            fill_r(port, left + col, cy - span, left + col + 1, cy + span + 1, rgb);
        }
    }
}

static void paint_edit_btn(const slit__port *port, slit__rect r, const wchar_t *txt, int active, int hovered, int danger, const slit__look *k) {
    if (r.r <= r.l || r.b <= r.t) return;
    unsigned bg = active ? k->c[danger ? SLIT__C_DANGER : SLIT__C_ACCENT] : k->c[hovered ? SLIT__C_SELECT : SLIT__C_BG3];
    unsigned fg = k->c[active ? SLIT__C_ON_ACCENT : SLIT__C_FG];
    port->fill(port->ctx, r, bg);
    ring(port, r, 1, k->c[SLIT__C_LINE]);
    port->text(port->ctx, r, txt, wlen(txt), SLIT__FONT_NORMAL, fg, SLIT__TEXT_CENTER);
}

static void paint_edit_chrome(const slit__panel *p, const slit__port *port, const slit__look *k, int inl) {
    if (p->edit_hdr.r <= p->edit_hdr.l || p->edit_hdr.b <= p->edit_hdr.t) return;
    port->fill(port->ctx, p->edit_hdr, k->c[SLIT__C_BG2]);
    fill_r(port, p->edit_hdr.l, p->edit_hdr.b, p->edit_hdr.r, p->edit_hdr.b + 1, k->c[SLIT__C_LINE]);
    const slit__box *lb = edit_label_box(p, p->editing);
    const wchar_t *lbl = lb ? lb->text : L"Edit";
    int llen = lb ? lb->len : 4;
    int right_lim = p->edit_ok.r > p->edit_ok.l ? p->edit_ok.l :
                    (p->edit_cancel.r > p->edit_cancel.l ? p->edit_cancel.l : p->edit_hdr.r);
    if (right_lim - p->m.gap > p->edit_hdr.l + p->m.pad)
        text_r(port, p->edit_hdr.l + p->m.pad, p->edit_hdr.t, right_lim - p->m.gap, p->edit_hdr.b,
               lbl, llen, SLIT__FONT_BOLD, k->c[SLIT__C_FG], SLIT__TEXT_ELLIPSIS);
    paint_edit_btn(port, p->edit_ok, p->unicode ? L"\x2713" : L"OK", p->edit_btn_press == 1, p->edit_btn_hover == 1 && !p->edit_btn_press, 0, k);
    paint_edit_btn(port, p->edit_cancel, p->unicode ? L"\x00D7" : L"X", p->edit_btn_press == 2, p->edit_btn_hover == 2 && !p->edit_btn_press, 1, k);
    if (inl && p->edit_grip.r > p->edit_grip.l && p->edit_grip.b > p->edit_grip.t) {
        fill_r(port, p->edit_hdr.l, p->edit_grip.t, p->edit_hdr.r, p->edit_grip.b, k->c[SLIT__C_BG2]);
        fill_r(port, p->edit_hdr.l, p->edit_grip.t, p->edit_hdr.r, p->edit_grip.t + 1, k->c[SLIT__C_BG3]);
        int gx = p->edit_grip.r - 3, gy = p->edit_grip.b - 3;
        for (int s = 0; s < 3; s++) {
            int len = 3 + s * 3;
            fill_r(port, gx - len, gy - s * 2 - 1, gx - s * 2, gy - s * 2, k->c[SLIT__C_LINE]);
        }
    }
}
static void paint_arrow_btn(const slit__port *port, slit__rect r, int dir, int active, int hovered, const slit__look *k) {
    port->fill(port->ctx, r, k->c[active ? SLIT__C_ACCENT : hovered ? SLIT__C_SELECT : SLIT__C_BG3]);
    draw_arrow(port, r, dir, k->c[active ? SLIT__C_ON_ACCENT : SLIT__C_FG]);
}
static void paint_scrollbar(const slit__port *port, slit__rect bar, slit__rect track, slit__rect thumb,
                            slit__rect a0, slit__rect a1, int h, int bar_w, int drag, int idle,
                            int ps, int hs, const slit__look *k) {
    int ins = bar_w >= 24 ? 4 : 3;
    if (h ? track.r > track.l : track.b > track.t) port->fill(port->ctx, track, k->c[SLIT__C_BG2]);
    fill_r(port, bar.l, bar.t, h ? bar.r : bar.l + 1, h ? bar.t + 1 : bar.b, k->c[SLIT__C_BG3]);
    if (h ? thumb.r > thumb.l : thumb.b > thumb.t) {
        if (h && thumb.b - thumb.t > 2 * ins + 2 && thumb.r - thumb.l > 2) { thumb.t += ins; thumb.b -= ins; }
        else if (!h && thumb.r - thumb.l > 2 * ins + 2 && thumb.b - thumb.t > 2) { thumb.l += ins; thumb.r -= ins; }
        port->fill(port->ctx, thumb, k->c[drag ? SLIT__C_FG : (idle && hs == SLIT__HIT_THUMB ? SLIT__C_ACCENT : SLIT__C_LINE)]);
    }
    paint_arrow_btn(port, a0, h ? 2 : 0, ps == SLIT__HIT_UP, idle && hs == SLIT__HIT_UP, k);
    paint_arrow_btn(port, a1, h ? 3 : 1, ps == SLIT__HIT_DOWN, idle && hs == SLIT__HIT_DOWN, k);
    if (h ? a0.r > a0.l : a0.b > a0.t) fill_r(port, h ? a0.r - 1 : a0.l, h ? a0.t : a0.b - 1, a0.r, a0.b, k->c[SLIT__C_BG2]);
}
static void paint_meter(const slit__panel *p, const slit__port *port, const slit__box *b, const slit__item *it,
                        slit__rect br, slit__rect tr, const slit__paint *s, unsigned tflags, const slit__look *k) {
    slit__rect ir = { br.l + 1, br.t + 1, br.r - 1, br.b - 1 };
    int sb = b->style & 0x0F;
    unsigned fc = k->c[SLIT__C_ACCENT];
    if (b->flags & SLIT__BF_DISABLED) fc = k->c[SLIT__C_LINE];
    else if (b->flags & SLIT__BF_RGB) fc = b->rgb;
    else if (sb == SLIT__S_SUCCESS) fc = k->c[SLIT__C_SUCCESS];
    else if (sb == SLIT__S_WARN) fc = k->c[SLIT__C_WARN];
    else if (sb == SLIT__S_ERROR) fc = k->c[SLIT__C_DANGER];
    unsigned fill_fg = (fc == k->c[SLIT__C_ACCENT]) ? k->c[SLIT__C_ON_ACCENT] : slit__text_on(fc);
    slit__rect mt = { tr.l + p->m.pad, tr.t, tr.r - p->m.pad, tr.b };
    if (it->len > 0 && mt.r > mt.l) port->text(port->ctx, mt, it->text, it->len, s->font, s->fg, tflags);
    int fl = 0, fr = 0;
    if (ir.r > ir.l && ir.b > ir.t && slit__meter_fill_px(b->value, b->min, b->max, ir.r - ir.l, &fl, &fr)) {
        slit__rect frect = { ir.l + fl, ir.t, ir.l + fr, ir.b };
        port->fill(port->ctx, frect, fc);
        if (it->len > 0 && mt.r > mt.l && port->clip) {
            slit__rect cr = {
                frect.l > p->content.l ? frect.l : p->content.l,
                frect.t > p->content.t ? frect.t : p->content.t,
                frect.r < p->content.r ? frect.r : p->content.r,
                frect.b < p->content.b ? frect.b : p->content.b,
            };
            if (cr.r > cr.l && cr.b > cr.t) {
                port->clip(port->ctx, &cr);
                port->text(port->ctx, mt, it->text, it->len, s->font, fill_fg, tflags);
                port->clip(port->ctx, 0);
                port->clip(port->ctx, &p->content);
            }
        }
    }
    ring(port, br, 1, k->c[SLIT__C_LINE]);
}
static void paint_edit_area(const slit__panel *p, const slit__port *port, const slit__look *k) {
    int active = p->editing >= 0 && !is_inline_edit(p, p->editing);
    int vp = edit_vpad(p);
    if (active && p->edit_hdr.r > p->edit_hdr.l) {
        port->fill(port->ctx, p->edit_area, k->c[SLIT__C_EDIT_BG]);
        paint_edit_chrome(p, port, k, 0);
        ring(port, p->edit_area, p->ring, k->c[SLIT__C_RING]);
        return;
    }
    port->fill(port->ctx, p->edit_area, k->c[SLIT__C_BG2]);
    fill_r(port, p->edit_area.l, p->edit_area.t, p->edit_area.r, p->edit_area.t + 1, k->c[SLIT__C_LINE]);
    if (active) {
        slit__rect inr = (p->edit_box.r > p->edit_box.l && p->edit_box.b > p->edit_box.t) ? p->edit_box : p->edit_area;
        port->fill(port->ctx, inr, k->c[SLIT__C_EDIT_BG]);
        ring(port, inr, p->ring, k->c[SLIT__C_RING]);
        const slit__box *lb = edit_label_box(p, p->editing);
        if (lb && inr.l > p->edit_area.l + p->m.pad + p->m.gap && p->edit_area.b - vp > p->edit_area.t + vp)
            text_r(port, p->edit_area.l + p->m.pad, p->edit_area.t + vp, inr.l - p->m.gap, p->edit_area.b - vp,
                   lb->text, lb->len, SLIT__FONT_BOLD, k->c[SLIT__C_FG], SLIT__TEXT_ELLIPSIS);
        return;
    }
    int t_t = p->edit_area.t + vp, t_b = p->edit_area.t + p->m.line_h - vp;
    if (t_b > p->edit_area.b - vp) t_b = p->edit_area.b - vp;
    if (t_b < t_t) t_b = t_t;
    int t_l = p->edit_area.l + p->m.pad, t_r = p->edit_area.r - p->m.pad;
    int f = p->focus;                    /* a focused, closed EDIT box: say how to open it */
    if (p->editing < 0 && f >= 0 && f < p->n && p->capturing < 0 && p->box[f].behaviour == SLIT__B_EDIT &&
        slit__box_focusable(&p->box[f])) {
        static const wchar_t hint[] = L"Enter: edit";
        int hw = port->measure(port->ctx, hint, 11, SLIT__FONT_NORMAL, 0);
        if (hw > 0 && t_r - hw > t_l) {
            text_r(port, t_r - hw, t_t, t_r, t_b, hint, 11, SLIT__FONT_NORMAL, k->c[SLIT__C_MUTED], 0);
            t_r -= hw + p->m.gap;
        }
    }
    if (p->status && t_r > t_l)
        text_r(port, t_l, t_t, t_r, t_b, p->status, p->status_len, SLIT__FONT_NORMAL, k->c[SLIT__C_MUTED], SLIT__TEXT_ELLIPSIS);
}

static unsigned box_align(const slit__box *b) {
    if (b->flags & SLIT__BF_ALIGN_LEFT) return 0;
    if (b->flags & SLIT__BF_ALIGN_CENTER) return SLIT__TEXT_CENTER;
    if (b->flags & SLIT__BF_ALIGN_RIGHT) return SLIT__TEXT_RIGHT;
    if (b->behaviour == SLIT__B_PRESS || b->behaviour == SLIT__B_METER) return SLIT__TEXT_CENTER;
    if (b->behaviour == SLIT__B_PICK && b->form != SLIT__PICK_RADIO) return SLIT__TEXT_CENTER;
    if (b->flags & SLIT__BF_RGB) return SLIT__TEXT_CENTER;
    return 0;
}

void slit__panel_paint(const slit__panel *p, const slit__port *port) {
    const slit__look *k = p->look;
    int hints = p->show_keys && p->editing < 0;
    port->fill(port->ctx, (slit__rect){ p->view.l, p->view.t, p->view.r, p->edit_area.t }, k->c[SLIT__C_BG]);
    if (port->clip) port->clip(port->ctx, &p->content);
    for (int i = 0; i < p->nfrag; i++) {
        const slit__frag *f = &p->frags[i];
        if (f->line < p->top || f->line >= p->top + p->visible) continue;
        const slit__box *b = &p->box[f->item];
        if (b->kind != SLIT__BOX) continue;
        slit__rect r = on_screen(p, f->r);
        int bh = b->behaviour;
        int focusable = slit__box_focusable(b);
        int is_press = focusable && f->item == p->pressed && p->press_inside;
        int is_hover = focusable && f->item == p->hover && p->pressed < 0;
        int is_key = (bh == SLIT__B_NONE && (b->style & 0x0F) == SLIT__S_KEY);
        int is_choice = (bh == SLIT__B_PICK && b->form == SLIT__PICK_CHOICE);
        int is_tab = (bh == SLIT__B_PICK && b->form == SLIT__PICK_TAB);
        int styled = bh == SLIT__B_PRESS || bh == SLIT__B_EDIT || bh == SLIT__B_KEYS ||
                     bh == SLIT__B_METER || bh == SLIT__B_CAPTURE ||
                     is_choice || is_tab || (b->flags & SLIT__BF_RGB) || is_key;
        int is_menu_row = (p->framed && bh == SLIT__B_PRESS);
        int vy = (!is_menu_row && styled && (r.b - r.t) >= 21) ? ((r.b - r.t) >= 24 ? 2 : 1) : 0;
        slit__rect br = { r.l, r.t + vy, r.r, r.b - vy };
        unsigned st = (f->item == p->focus ? SLIT__ST_FOCUS : 0) |
                      (is_press ? SLIT__ST_PRESSED : is_hover ? SLIT__ST_HOVER : 0);
        slit__paint s = slit__box_paint(b, st, k);
        int live = (bh == SLIT__B_CAPTURE && f->item == p->capturing) || f->item == p->keys_live;
        if (live) {                              /* KEYS keeps its muted placeholder */
            s.has_fill = 1; s.fill = k->c[SLIT__C_EDIT_BG];
            if (bh == SLIT__B_CAPTURE) s.fg = k->c[SLIT__C_FG];
        }
        if (is_menu_row && !is_press && !is_hover &&
            !(b->flags & (SLIT__BF_DEFAULT | SLIT__BF_RGB | SLIT__BF_DISABLED))) {
            s.has_fill = (st & SLIT__ST_FOCUS) != 0;
            s.fill = k->c[SLIT__C_BG2];
        }
        if (s.has_fill) port->fill(port->ctx, br, s.fill);
        else if (is_key) port->fill(port->ctx, br, k->c[SLIT__C_BG2]);
        const slit__item *it = &p->items[f->item];
        slit__rect tr = br;
        if (is_press) { tr.t++; tr.b++; }
        unsigned af = box_align(b);
        unsigned tflags = (b->width > 0 ? SLIT__TEXT_ELLIPSIS : 0) | af;
        if (it->key_explicit) tflags |= (hints && it->key_explicit == 1) ? SLIT__TEXT_SHOWPREFIX : SLIT__TEXT_HIDEPREFIX;
        int single = (f->start == 0 && f->len == it->len), drawn = 0;
        int is_toggle_radio = (bh == SLIT__B_TOGGLE || (bh == SLIT__B_PICK && b->form == SLIT__PICK_RADIO));
        int ul_l = 0, ul_r = 0;
        if (single && af == 0 && is_toggle_radio) {
            int g1 = bh == SLIT__B_TOGGLE ? SLIT__G_ON : SLIT__G_RADIO_ON;
            int g2 = bh == SLIT__B_TOGGLE ? SLIT__G_OFF : SLIT__G_RADIO_OFF;
            int gw = max_glyph_w(port, p->unicode, g1, g2, s.font, 0);
            const wchar_t *g = slit__glyph(p->unicode, b->value ? g1 : g2);
            unsigned gc = k->c[(b->flags & SLIT__BF_DISABLED) ? SLIT__C_LINE : b->value ? SLIT__C_ACCENT : SLIT__C_LINE];
            int x = tr.l + p->m.pad;
            text_r(port, x, tr.t, x + gw, tr.b, g, wlen(g), s.font, gc, SLIT__TEXT_CENTER);
            ul_l = x; ul_r = x + gw;
            if (b->text && b->len > 0) {
                int tx = x + gw + port->measure(port->ctx, L" ", 1, s.font, 0);
                text_r(port, tx, tr.t, tr.r - p->m.pad, tr.b, b->text, b->len, s.font, s.fg, tflags);
                ul_r = tx + port->measure(port->ctx, b->text, b->len, s.font, 0);
            }
            if (ul_r > tr.r - p->m.pad) ul_r = tr.r - p->m.pad;
            drawn = 1;
        } else if (single && is_choice) {
            const wchar_t *ct = (b->choices && b->max >= b->min && b->value >= b->min && b->value <= b->max)
                                ? b->choices[(unsigned)b->value - (unsigned)b->min] : L"";
            int cw = (br.b - br.t) >= 16 ? (br.b - br.t) : 16;
            if (cw > (br.r - br.l) / 3) cw = (br.r - br.l) / 3;
            int right_t = tr.r - cw - 2;
            if (right_t < tr.l + p->m.pad) right_t = tr.l + p->m.pad;
            text_r(port, tr.l + p->m.pad, tr.t, right_t, tr.b, ct, wlen(ct), s.font, s.fg, tflags);
            if (cw >= 10) {
                slit__rect ar = { br.r - cw, br.t, br.r, br.b };
                fill_r(port, ar.l, br.t + 3, ar.l + 1, br.b - 3, k->c[SLIT__C_BG3]);
                draw_arrow(port, ar, 1, s.fg);
            }
            drawn = 1;
        } else if (single && bh == SLIT__B_RANGE) {
            int cg = max_glyph_w(port, p->unicode, SLIT__G_FULL, SLIT__G_EMPTY, s.font, 0);
            int full = slit__range_full(b->value, b->min, b->max);
            int x = tr.l + p->m.pad;
            unsigned cf = k->c[(b->flags & SLIT__BF_DISABLED) ? SLIT__C_LINE : SLIT__C_ACCENT];
            unsigned ce = k->c[(b->flags & SLIT__BF_DISABLED) ? SLIT__C_BG3 : SLIT__C_LINE];
            for (int j = 0; j < 10; j++, x += cg)
                text_r(port, x, tr.t, x + cg, tr.b,
                       slit__glyph(p->unicode, j < full ? SLIT__G_FULL : SLIT__G_EMPTY), 1, s.font,
                       j < full ? cf : ce, SLIT__TEXT_CENTER);
            if (it->len > 10)
                text_r(port, x, tr.t, tr.r - p->m.pad, tr.b,
                       it->text + 10, it->len - 10, s.font, s.fg, b->width > 0 ? SLIT__TEXT_ELLIPSIS : 0);
            drawn = 1;
        } else if (single && bh == SLIT__B_METER) {
            paint_meter(p, port, b, it, br, tr, &s, tflags, k);
            drawn = 1;
        }
        if (!drawn) {
            text_r(port, tr.l + p->m.pad, tr.t, tr.r - p->m.pad, tr.b, it->text + f->start, f->len,
                   s.font, s.fg, tflags);
            if (is_toggle_radio) {
                int tw = port->measure(port->ctx, it->text + f->start, f->len, s.font, 0);
                int avail = (tr.r - p->m.pad) - (tr.l + p->m.pad);
                if (avail < 0) avail = 0;
                if (tw > avail) tw = avail;
                ul_l = tr.l + p->m.pad + (af == SLIT__TEXT_CENTER ? (avail - tw) / 2 : af == SLIT__TEXT_RIGHT ? avail - tw : 0);
                ul_r = ul_l + tw;
            }
        }
        if (is_press) ring(port, br, p->ring, k->c[SLIT__C_ACCENT]);
        else if ((st & SLIT__ST_FOCUS) || live) ring(port, br, p->ring, k->c[SLIT__C_RING]);
        else if (is_hover) {
            if (!is_menu_row) ring(port, br, 1, k->c[SLIT__C_LINE]);
            int uh = clamp_i(p->ring > 2 ? p->ring : 2, 0, br.b - br.t);
            fill_r(port, br.l, br.b - uh, br.r, br.b, k->c[(b->flags & SLIT__BF_DEFAULT) ? SLIT__C_RING : SLIT__C_ACCENT]);
        } else if (is_menu_row && !(b->flags & SLIT__BF_DEFAULT) && f->line + 1 < p->lines && br.b > br.t + 1)
            fill_r(port, br.l, br.b - 1, br.r, br.b, k->c[SLIT__C_BG3]);
        else if (is_tab) {
            int th = clamp_i(b->value ? (p->ring > 2 ? p->ring : 3) : 1, 0, br.b - br.t);
            fill_r(port, br.l, br.b - th, br.r, br.b, k->c[b->value ? SLIT__C_ACCENT : SLIT__C_BG3]);
        } else if (is_choice || bh == SLIT__B_EDIT || is_key || (bh == SLIT__B_PRESS && !(b->flags & SLIT__BF_DEFAULT))) {
            ring(port, br, 1, k->c[SLIT__C_LINE]);
            if (bh == SLIT__B_EDIT && br.b - br.t >= 4) fill_r(port, br.l + 1, br.b - 2, br.r - 1, br.b - 1, k->c[SLIT__C_LINE]);
        } else if (bh == SLIT__B_NONE && (b->style & 0x0F) == SLIT__S_HEADING && r.b > r.t + 2)
            fill_r(port, r.l, r.b - 1, r.r, r.b, k->c[SLIT__C_BG3]);
        else if (is_toggle_radio && !(b->flags & SLIT__BF_DISABLED) && b->text && b->len > 0 && ul_r > ul_l && br.b > br.t + 2) {
            int uy = br.b - br.t >= 4 ? br.b - 2 : br.b - 1;
            fill_r(port, ul_l, uy, ul_r, uy + 1, k->c[SLIT__C_ACCENT]);
        }
        if (hints && f->start == 0 && it->key && focusable) {
            int kh = (br.b - br.t) - 2;
            int min_kw = p->m.cell > 0 ? p->m.cell + 4 : (p->m.line_h * 2) / 3;
            if (kh > min_kw) kh = min_kw;
            if (kh < 10) kh = br.b - br.t;
            int kw = kh > br.r - br.l ? br.r - br.l : kh;
            if (kw > 0 && kh > 0) {
                int bt = br.t + ((br.b - br.t) - kh) / 2, kr_r = br.l + 1 + kw > br.r ? br.r : br.l + 1 + kw;
                wchar_t kc = (wchar_t)it->key;
                fill_r(port, br.l + 1, bt, kr_r, bt + kh, k->c[(b->flags & SLIT__BF_DEFAULT) ? SLIT__C_RING : SLIT__C_ACCENT]);
                text_r(port, br.l + 1, bt, kr_r, bt + kh, &kc, 1, SLIT__FONT_KEY, k->c[SLIT__C_ON_ACCENT], SLIT__TEXT_CENTER);
            }
        }
    }
    if (port->clip) port->clip(port->ctx, 0);
    int idle = p->pressed < 0 && !p->drag;
    if (p->has_bar)
        paint_scrollbar(port, p->sb.bar, p->sb.track, p->sb.thumb, p->sb.up, p->sb.down,
                        0, p->bar_w, p->drag == 1, idle, p->press_sb, p->hover_sb, k);
    if (p->has_hbar)
        paint_scrollbar(port, p->hsb.bar, p->hsb.track, p->hsb.thumb, p->hsb.left, p->hsb.right,
                        1, p->bar_w, p->drag == 2, idle, p->press_hsb, p->hover_hsb, k);
    if (p->has_bar && p->has_hbar)
        fill_r(port, p->sb.bar.l, p->hsb.bar.t, p->content.r, p->content.b, k->c[SLIT__C_BG2]);
    if (p->editing >= 0 && is_inline_edit(p, p->editing) &&
        p->edit_box.r > p->edit_box.l && p->edit_box.b > p->edit_box.t) {
        port->fill(port->ctx, p->edit_box, k->c[SLIT__C_EDIT_BG]);
        paint_edit_chrome(p, port, k, 1);
        ring(port, p->edit_box, p->ring, k->c[SLIT__C_RING]);
    }
    if (p->edit_area.b > p->edit_area.t) paint_edit_area(p, port, k);
    if (p->framed && p->view.r - p->view.l >= 2 && p->view.b - p->view.t >= 2)
        ring(port, p->view, 1, k->c[SLIT__C_LINE]);
}

void slit__panel_reveal(slit__panel *p, int b) {
    int first = -1, last = -1, min_l = 0, max_r = 0;
    for (int i = 0; i < p->nfrag; i++) {
        if (p->frags[i].item != b) continue;
        if (first < 0) {
            first = last = p->frags[i].line;
            min_l = p->frags[i].r.l;
            max_r = p->frags[i].r.r;
        } else {
            last = p->frags[i].line;
            if (p->frags[i].r.l < min_l) min_l = p->frags[i].r.l;
            if (p->frags[i].r.r > max_r) max_r = p->frags[i].r.r;
        }
    }
    if (first < 0) return;
    if (last >= p->top + p->visible) p->top = last - p->visible + 1;
    if (first < p->top) p->top = first;
    if (p->view_w > 0) {
        if (max_r > p->scroll_x + p->view_w) p->scroll_x = max_r - p->view_w;
        if (min_l < p->scroll_x) p->scroll_x = min_l;
    }
    bar(p);
}

int slit__panel_box_rect(const slit__panel *p, int b, slit__rect *out) {
    if (!p || !out || b < 0 || b >= p->n || p->visible <= 0) return 0;
    int vr = p->has_bar ? p->sb.bar.l : p->content.r;
    int vb = p->has_hbar ? p->hsb.bar.t : p->content.b;
    int line_b = p->content.t + p->visible * p->m.line_h;
    if (line_b < vb) vb = line_b;
    for (int i = 0; i < p->nfrag; i++) {
        const slit__frag *f = &p->frags[i];
        if (f->item != b) continue;
        if (f->line < p->top || f->line >= p->top + p->visible) continue;
        slit__rect r = on_screen(p, f->r);
        r.l = r.l < p->content.l ? p->content.l : r.l;
        r.t = r.t < p->content.t ? p->content.t : r.t;
        r.r = r.r > vr ? vr : r.r;
        r.b = r.b > vb ? vb : r.b;
        if (r.r > r.l && r.b > r.t) { *out = r; return 1; }
    }
    return 0;
}

int slit__panel_find_box_rect(const slit__panel *p, int id, int index, slit__rect *out) {
    if (!p || !out) return 0;
    for (int i = 0; i < p->n; i++) {
        const slit__box *b = &p->box[i];
        if (b->kind != SLIT__BOX) continue;
        if (b->behaviour == SLIT__B_NONE && id == 0) continue;
        if (b->id == id && b->index == index) return slit__panel_box_rect(p, i, out);
    }
    return 0;
}

static unsigned buf_sum(const slit__box *x) {            /* FNV-1a of the text */
    unsigned h = 2166136261u;
    for (int i = 0; x->buf && i < x->cap && x->buf[i]; i++) h = (h ^ (unsigned)x->buf[i]) * 16777619u;
    return h;
}
static int edit_reflow(slit__panel *p, const slit__port *port, int old_h) {
    areas(p);
    if ((p->edit_area.b - p->edit_area.t) != old_h) return reflow(p, port) == 0;
    return 0;
}
int slit__panel_edit_open(slit__panel *p, const slit__port *port, int b) {
    if (b < 0 || b >= p->n || p->box[b].behaviour != SLIT__B_EDIT || (p->box[b].flags & SLIT__BF_DISABLED)) return 0;
    if (!port->edit_open) return 0;
    int inl = is_inline_edit(p, b);
    if (!inl && p->edit_lines <= 0) return 0;
    int old_h = p->edit_area.b - p->edit_area.t;
    p->editing = b; p->eid = p->box[b].id; p->eindex = p->box[b].index;
    p->edit_sum = buf_sum(&p->box[b]);
    reset_edit_state(p);
    p->show_keys = 0; p->hover = p->pressed = -1; p->press_inside = 0;
    set_focus(p, b);
    if (edit_reflow(p, port, old_h) || inl) slit__panel_reveal(p, b);
    else bar(p);
    int n = 0;
    while (p->box[b].buf && p->box[b].cap > 0 && n < p->box[b].cap && p->box[b].buf[n]) n++;
    slit__rect er = compute_edit_rects(p, port, &p->edit_box);
    port->edit_open(port->ctx, er, p->box[b].buf ? p->box[b].buf : L"", n, edit_flags_of(&p->box[b]));
    return 1;
}

int slit__panel_edit_live(slit__panel *p, const wchar_t *text, int len, slit__event *e) {
    if (!e) return 0;
    e->kind = 0;
    if (!p || p->editing < 0 || p->editing >= p->n) return 0;
    slit__box *x = &p->box[p->editing];
    if (x->behaviour != SLIT__B_EDIT || !(x->flags & SLIT__BF_EDIT_LIVE) || !x->buf || x->cap <= 0)
        return 0;
    int lim = x->cap - 1;
    int n = 0;
    if (text && len != 0) {
        while (n < lim && (len < 0 || n < len) && text[n]) {
            x->buf[n] = text[n];
            n++;
        }
    }
    x->buf[n] = 0;
    *e = (slit__event){ SLIT__B_EDIT, x->id, x->index, 1, x->buf };
    return 1;
}

int slit__panel_capture_key(slit__panel *p, unsigned vk, unsigned mods, int is_up, int extended, slit__event *e) {
    if (e) e->kind = 0;
    if (!p || p->capturing < 0 || !p->cap_ops || !p->cap_ops->key) return 0;
    return p->cap_ops->key(p, vk, mods, is_up, extended, e);
}
void slit__panel_capture_cancel(slit__panel *p) {
    if (!p || p->capturing < 0) return;
    if (p->cap_ops && p->cap_ops->cancel) p->cap_ops->cancel(p);
    else { p->capturing = -1; p->cap_pending_mod = 0; }
}

int slit__panel_edit_end(slit__panel *p, const slit__port *port, int commit, slit__event *e) {
    e->kind = 0;
    int b = p->editing;
    if (b < 0) return 0;
    slit__box *x = &p->box[b];
    if (commit && x->buf && x->cap > 0) {         /* 2: only if changed since it opened */
        port->edit_text(port->ctx, x->buf, x->cap);
        if (commit != 2 || buf_sum(x) != p->edit_sum) *e = (slit__event){ SLIT__B_EDIT, x->id, x->index, 0, x->buf };
    }
    port->edit_close(port->ctx);
    int old_h = p->edit_area.b - p->edit_area.t;
    p->editing = -1; p->drag = 0;
    p->edit_box = (slit__rect){ 0, 0, 0, 0 };
    reset_edit_state(p);
    if (!edit_reflow(p, port, old_h)) bar(p);
    return 1;
}

/* Space, Enter or a click on b. */
static int activate(slit__panel *p, const slit__port *port, int b, slit__event *e) {
    slit__box *x = &p->box[b];
    if (!slit__box_focusable(x)) return 0;
    switch (x->behaviour) {
    case SLIT__B_PRESS: break;
    case SLIT__B_TOGGLE: x->value = !x->value; break;
    case SLIT__B_PICK:
        if (x->form == SLIT__PICK_CHOICE) {
            if (x->max < x->min) return 0;
            x->value = (x->value >= x->max || x->value < x->min) ? x->min : (int)((unsigned)x->value + 1u);
            break;
        }
        clear_pick_group(p, x->form, x->group);
        x->value = 1; break;
    case SLIT__B_RANGE: return 1;
    case SLIT__B_EDIT: return slit__panel_edit_open(p, port, b);
    case SLIT__B_CAPTURE:
        if (p->cap_ops && p->cap_ops->activate && p->cap_ops->activate(p, b)) return 1;
        return 0;
    }
    *e = (slit__event){ x->behaviour, x->id, x->index, x->value, 0 };
    return 1;
}

/* Left and Right, Home and End, PgUp and PgDn on a value. */
static int step(slit__panel *p, int b, int dir, unsigned mag, int to, slit__event *e) {
    slit__box *x = &p->box[b];
    if (x->behaviour == SLIT__B_PICK && x->form != SLIT__PICK_CHOICE) {   /* move the choice in the group */
        if (to) return 0;
        for (int k = 1; k < p->n; k++) {
            int i = ((b + (dir > 0 ? k : -k)) % p->n + p->n) % p->n;
            slit__box *y = &p->box[i];
            if (y->behaviour == SLIT__B_PICK && y->form == x->form && y->group == x->group && slit__box_focusable(y)) {
                set_focus(p, i); slit__panel_reveal(p, i);
                clear_pick_group(p, x->form, x->group);
                y->value = 1;
                *e = (slit__event){ SLIT__B_PICK, y->id, y->index, 1, 0 };
                return 1;
            }
        }
        return 1;
    }
    if (x->behaviour != SLIT__B_RANGE && x->behaviour != SLIT__B_PICK) return 0;
    if (x->max < x->min) return 0;
    unsigned span = (unsigned)x->max - (unsigned)x->min;
    unsigned cur = x->value <= x->min ? 0u : x->value >= x->max ? span : (unsigned)x->value - (unsigned)x->min;
    int v = x->value;
    if (to < 0) v = x->min;
    else if (to > 0) v = x->max;
    else if (x->behaviour == SLIT__B_PICK) {     /* a choice wraps */
        if (dir > 0) v = (x->value < x->min || mag > span - cur) ? x->min : (int)((unsigned)x->min + cur + mag);
        else if (dir < 0) v = (x->value > x->max || mag > cur) ? x->max : (int)((unsigned)x->min + cur - mag);
    } else {
        if (dir > 0) { unsigned next = mag >= span - cur ? span : cur + mag; v = (int)((unsigned)x->min + next); }
        else if (dir < 0) { unsigned next = mag >= cur ? 0u : cur - mag; v = (int)((unsigned)x->min + next); }
    }
    if (v != x->value) { x->value = v; *e = (slit__event){ x->behaviour, x->id, x->index, v, 0 }; }
    return 1;
}

static int move_focus(slit__panel *p, int d) {
    int f = next_focus(p, p->focus >= 0 ? p->focus : (d > 0 ? -1 : 0), d);
    if (f < 0) return 0;
    set_focus(p, f); slit__panel_reveal(p, f);
    return 1;
}
/* Keyboard focus that lands on an EDIT box opens it, so typing goes straight in. */
int slit__panel_focus_open(slit__panel *p, const slit__port *port) {
    int f = p->focus;
    if (f < 0 || f >= p->n || p->editing >= 0 || p->box[f].behaviour != SLIT__B_EDIT) return 0;
    if ((p->box[f].flags & SLIT__BF_MULTILINE) && !is_inline_edit(p, f)) return 0;   /* Enter, F2, a click */
    return slit__panel_edit_open(p, port, f);
}
static int arrive(slit__panel *p, const slit__port *port, int d) {
    if (!move_focus(p, d)) return 0;
    slit__panel_focus_open(p, port);
    return 1;
}
static int scroll(slit__panel *p, int to) { p->top = to; bar(p); return 1; }
static int hscroll(slit__panel *p, int to) { p->scroll_x = to; bar(p); return 1; }
static int hstep_px(const slit__panel *p) { return p->m.cell > 0 ? 2 * p->m.cell : (p->m.line_h > 0 ? p->m.line_h : 16); }

int slit__panel_alt(slit__panel *p, int on) {
    int next = (on && p->editing < 0 && p->capturing < 0) ? 1 : 0;
    if (p->show_keys == next) return 0;
    p->show_keys = next;
    return 1;
}

int slit__panel_key(slit__panel *p, const slit__port *port, unsigned vk, unsigned mods, slit__event *e) {
    e->kind = 0;
    int ctrl = mods & SLIT__M_CTRL, f = p->focus;
    if (p->capturing >= 0) return slit__panel_capture_key(p, vk, mods, 0, 0, e);
    if (p->editing >= 0) {                       /* the native box sends only these here */
        int multi = p->box[p->editing].flags & SLIT__BF_MULTILINE;
        if (vk == SLIT__K_ENTER && (ctrl || !multi)) return slit__panel_edit_end(p, port, 1, e);
        if (vk == SLIT__K_ESC) return slit__panel_edit_end(p, port, 0, e);
        if (vk == SLIT__K_TAB && !ctrl) { slit__panel_edit_end(p, port, 2, e); arrive(p, port, (mods & SLIT__M_SHIFT) ? -1 : 1); return 1; }
        if ((vk == SLIT__K_UP || vk == SLIT__K_DOWN) && !multi && !ctrl) {
            slit__panel_edit_end(p, port, 2, e); arrive(p, port, vk == SLIT__K_DOWN ? 1 : -1); return 1;
        }
        return 0;
    }
    if (mods & SLIT__M_ALT) {
        if (!ctrl) {
            unsigned char k = (vk <= 0x7Fu) ? fold_key((wchar_t)vk) : 0;
            if (k) {
                for (int i = 0; i < p->n; i++) {
                    if (p->items[i].key == k && slit__box_focusable(&p->box[i])) {
                        set_focus(p, i);
                        slit__panel_reveal(p, i);
                        p->show_keys = 0;
                        slit__panel_focus_open(p, port);
                        return 1;
                    }
                }
            }
        }
        return 0;
    }
    const slit__box *x = f >= 0 ? &p->box[f] : 0;
    int range = x && x->behaviour == SLIT__B_RANGE, page = x && x->step > 0 ? x->step : 1;
    int consumed = 0;
    switch (vk) {
    case SLIT__K_TAB: consumed = ctrl ? 0 : arrive(p, port, (mods & SLIT__M_SHIFT) ? -1 : 1); break;
    case SLIT__K_UP: consumed = arrive(p, port, -1); break;
    case SLIT__K_DOWN: consumed = arrive(p, port, 1); break;
    case SLIT__K_LEFT: case SLIT__K_RIGHT: {
        int d = vk == SLIT__K_RIGHT ? 1 : -1;
        consumed = (!ctrl && x) ? step(p, f, d, (unsigned)page, 0, e) : 0;
        if (!consumed && !ctrl) consumed = arrive(p, port, d);
        break;
    }
    case SLIT__K_HOME: case SLIT__K_END:
        if (ctrl || !range) {
            if (p->visible > 0 && p->lines > p->visible)
                consumed = scroll(p, vk == SLIT__K_HOME ? 0 : p->lines);
        } else consumed = step(p, f, 0, 0u, vk == SLIT__K_HOME ? -1 : 1, e);
        break;
    case SLIT__K_PGUP: case SLIT__K_PGDN: {
        int d = vk == SLIT__K_PGDN ? 1 : -1;
        if (range && !ctrl) {
            unsigned span = x->max > x->min ? (unsigned)x->max - (unsigned)x->min : 0u;
            unsigned big = span / 10u;
            consumed = step(p, f, d, big > (unsigned)page ? big : (unsigned)page, 0, e);
        } else if (p->visible > 0 && p->lines > p->visible) {
            consumed = scroll(p, p->top + d * (p->visible > 1 ? p->visible - 1 : 1));
        }
        break;
    }
    case SLIT__K_SPACE: consumed = x ? activate(p, port, f, e) : 0; break;
    case SLIT__K_F2: consumed = x && (x->behaviour == SLIT__B_EDIT || x->behaviour == SLIT__B_CAPTURE) ? activate(p, port, f, e) : 0; break;
    case SLIT__K_ENTER:
        if (x && (x->behaviour == SLIT__B_PRESS || x->behaviour == SLIT__B_EDIT || x->behaviour == SLIT__B_CAPTURE))
            consumed = activate(p, port, f, e);
        else {
            for (int i = 0; i < p->n; i++)
                if ((p->box[i].flags & SLIT__BF_DEFAULT) && slit__box_focusable(&p->box[i])) {
                    consumed = activate(p, port, i, e); break;
                }
        }
        break;
    case SLIT__K_ESC:
        for (int i = 0; i < p->n; i++)
            if ((p->box[i].flags & SLIT__BF_CANCEL) && slit__box_focusable(&p->box[i])) {
                consumed = activate(p, port, i, e); break;
            }
        break;
    }
    if (consumed) p->show_keys = 0;
    return consumed;
}

static int range_at_x(slit__panel *p, const slit__port *port, int b, slit__rect r, int fx, slit__event *e) {
    slit__box *bx = &p->box[b];
    const slit__item *it = &p->items[b];
    int at = fx - r.l - p->m.pad;
    int cg = max_glyph_w(port, p->unicode, SLIT__G_FULL, SLIT__G_EMPTY, it->font, 0);
    int cell = at < 0 ? -1 : (cg > 0 ? at / cg : 10);
    if (cell >= 10 || bx->max < bx->min) return 0;   /* on the number: nothing */
    unsigned span = (unsigned)bx->max - (unsigned)bx->min;
    unsigned off = 0;
    if (cell >= 0) {
        unsigned c = (unsigned)(cell + 1);
        off = c * (span / 10u) + (c * (span % 10u)) / 10u;
    }
    unsigned s = bx->step > 0 ? (unsigned)bx->step : 1u;
    if (s > 1u && off > 0u) {
        unsigned q = off / s, rem = off % s;
        if (rem >= s - s / 2u) off = (q >= span / s) ? span : (q + 1u) * s;
        else off = q * s;
    }
    int v = (int)((unsigned)bx->min + off);
    if (v != bx->value) { bx->value = v; *e = (slit__event){ SLIT__B_RANGE, bx->id, bx->index, v, 0 }; return 1; }
    return 0;
}

static int in_content_viewport(const slit__panel *p, int x, int y) {
    if (!slit__rect_has(p->content, x, y)) return 0;
    if (p->has_bar && x >= p->sb.bar.l) return 0;
    if (p->has_hbar && y >= p->hsb.bar.t) return 0;
    return 1;
}

static int box_at(const slit__panel *p, int x, int y, int *fx_out, int *frag_out) {
    if (!in_content_viewport(p, x, y)) return -1;
    int fx = x - p->content.l + p->scroll_x;
    int fy = y - p->content.t + p->top * p->m.line_h;
    int k = slit__flow_hit(p->frags, p->nfrag, fx, fy);
    if (k < 0) return -1;
    int b = p->frags[k].item;
    if (b < 0 || b >= p->n || !slit__box_focusable(&p->box[b])) return -1;
    if (fx_out) *fx_out = fx;
    if (frag_out) *frag_out = k;
    return b;
}

static int edit_btn_at(const slit__panel *p, int x, int y) {
    if (p->editing < 0) return 0;
    if (p->edit_ok.r > p->edit_ok.l && slit__rect_has(p->edit_ok, x, y)) return 1;
    if (p->edit_cancel.r > p->edit_cancel.l && slit__rect_has(p->edit_cancel, x, y)) return 2;
    return 0;
}

static int edit_resize_hit(const slit__panel *p, int x, int y) {
    if (p->editing < 0 || !(p->box[p->editing].flags & SLIT__BF_MULTILINE)) return 0;
    if (is_inline_edit(p, p->editing)) {
        slit__rect o = p->edit_box;
        if (o.r <= o.l || o.b <= o.t || !slit__rect_has(o, x, y)) return 0;
        if (p->edit_grip.r > p->edit_grip.l && slit__rect_has(p->edit_grip, x, y)) return 6;
        int m = 0;
        if (x >= o.r - 6 && y >= p->edit_hdr.b) m |= 2;
        if (y >= o.b - 6 && !slit__rect_has(p->edit_hdr, x, y)) m |= 4;
        return m;
    }
    if (edit_btn_at(p, x, y)) return 0;
    if ((p->edit_hdr.r > p->edit_hdr.l && slit__rect_has(p->edit_hdr, x, y)) ||
        (y >= p->edit_area.t && y < p->edit_area.t + 5 && x >= p->edit_area.l && x < p->edit_area.r))
        return 8;
    return 0;
}

static int resize_cursor(int rm) {
    if (rm == 6) return 4;
    if (rm == 2) return 2;
    return (rm == 4 || rm == 8) ? 3 : 0;
}
int slit__panel_edit_cursor(const slit__panel *p, int x, int y) {
    if (!p || p->editing < 0 || !(p->box[p->editing].flags & SLIT__BF_MULTILINE)) return 0;
    if (p->drag == 4) return 1;
    if (p->drag == 5) return resize_cursor(p->edit_drag_mode);
    int cur = resize_cursor(edit_resize_hit(p, x, y));
    if (cur) return cur;
    if (edit_btn_at(p, x, y)) return 0;
    if (is_inline_edit(p, p->editing) && p->edit_hdr.r > p->edit_hdr.l && slit__rect_has(p->edit_hdr, x, y)) return 1;
    return 0;
}

int slit__panel_hover(slit__panel *p, int x, int y) {
    int nh = -1, nhsb = SLIT__HIT_NONE, nhhsb = SLIT__HIT_NONE, neb = 0;
    if (p->editing < 0) {
        if (p->has_bar && slit__rect_has(p->sb.bar, x, y)) nhsb = slit__scrollbar_hit(&p->sb, x, y);
        else if (p->has_hbar && slit__rect_has(p->hsb.bar, x, y)) nhhsb = slit__hscrollbar_hit(&p->hsb, x, y);
        else nh = box_at(p, x, y, 0, 0);
    } else {
        neb = edit_btn_at(p, x, y);
    }
    if (nh == p->hover && nhsb == p->hover_sb && nhhsb == p->hover_hsb && neb == p->edit_btn_hover) return 0;
    p->hover = nh; p->hover_sb = nhsb; p->hover_hsb = nhhsb; p->edit_btn_hover = neb;
    return 1;
}

int slit__panel_hover_leave(slit__panel *p) {
    if (p->hover < 0 && p->hover_sb == SLIT__HIT_NONE && p->hover_hsb == SLIT__HIT_NONE && !p->edit_btn_hover) return 0;
    p->hover = -1; p->hover_sb = SLIT__HIT_NONE; p->hover_hsb = SLIT__HIT_NONE; p->edit_btn_hover = 0;
    return 1;
}

int slit__panel_cancel_press(slit__panel *p) {
    int chg = p->drag != 0 || p->pressed >= 0 || p->press_sb != SLIT__HIT_NONE || p->press_hsb != SLIT__HIT_NONE ||
              p->edit_drag_mode != 0 || p->edit_btn_press != 0;
    p->drag = 0; p->pressed = -1; p->press_inside = 0;
    p->press_sb = SLIT__HIT_NONE; p->press_hsb = SLIT__HIT_NONE;
    p->edit_drag_mode = 0; p->edit_btn_press = 0;
    return chg;
}

/* A click outside the open box commits it. Returns 1 when the click is spent: the commit made an
 * event (click_again asks the caller to send the click once more after delivering it), or the
 * click was on the edited box itself. Otherwise the click acts as usual. */
static int leave_by_click(slit__panel *p, const slit__port *port, int x, int y, slit__event *e) {
    int was = p->editing;
    slit__panel_edit_end(p, port, 2, e);
    if (e->kind) { p->click_again = 1; return 1; }
    return box_at(p, x, y, 0, 0) == was;
}
static int sb_hit_act(slit__panel *p, int x, int y, int track_press) {
    int h = 0, hit;
    if (p->has_bar && slit__rect_has(p->sb.bar, x, y)) hit = slit__scrollbar_hit(&p->sb, x, y);
    else if (p->has_hbar && slit__rect_has(p->hsb.bar, x, y)) { h = 1; hit = slit__hscrollbar_hit(&p->hsb, x, y); }
    else return -1;
    int st = h ? hstep_px(p) : 1;
    int pg = h ? (p->view_w > st ? p->view_w - st : st) : (p->visible > 1 ? p->visible - 1 : 1);
    int pos = h ? p->scroll_x : p->top;
    if (hit == SLIT__HIT_THUMB) {
        p->drag = h ? 2 : 1;
        p->drag_off = h ? (x - p->hsb.thumb.l) : (y - p->sb.thumb.t);
        return 1;
    }
    if (hit == SLIT__HIT_UP || hit == SLIT__HIT_DOWN) {
        if (track_press) { if (h) p->press_hsb = hit; else p->press_sb = hit; }
        pos += (hit == SLIT__HIT_UP) ? -st : st;
    } else if (hit == SLIT__HIT_PAGE_UP || hit == SLIT__HIT_PAGE_DOWN) {
        pos += (hit == SLIT__HIT_PAGE_UP) ? -pg : pg;
    } else return 1;
    return h ? hscroll(p, pos) : scroll(p, pos);
}

int slit__panel_down(slit__panel *p, const slit__port *port, int x, int y, slit__event *e) {
    e->kind = 0;
    int chg = 0;
    if (p->show_keys) { p->show_keys = 0; chg = 1; }
    if (p->capturing >= 0) { slit__panel_capture_cancel(p); return 1; }
    if (p->editing >= 0) {
        int btn = edit_btn_at(p, x, y);
        if (btn) { p->edit_btn_press = btn; p->edit_btn_hover = btn; return 1; }
        int inl = is_inline_edit(p, p->editing);
        int rm = edit_resize_hit(p, x, y);
        int hdr = !rm && inl && (p->box[p->editing].flags & SLIT__BF_MULTILINE) &&
                  p->edit_hdr.r > p->edit_hdr.l && slit__rect_has(p->edit_hdr, x, y);
        if (rm || hdr) {
            p->drag = hdr ? 4 : 5; p->edit_drag_mode = hdr ? 1 : rm;
            p->edit_drag_x = x; p->edit_drag_y = y;
            if (rm == 8) p->edit_drag_start = p->edit_area;
            else { p->edit_drag_start = p->edit_user = p->edit_box; p->edit_custom = 1; }
            return 1;
        }
        slit__rect er = inl ? p->edit_box : p->edit_area;
        if (slit__rect_has(er, x, y)) return chg;
        if (leave_by_click(p, port, x, y, e)) return 1;   /* else the click goes on below */
        chg = 1;
    }
    int sb_r = sb_hit_act(p, x, y, 1);
    if (sb_r >= 0) return sb_r;
    if (!in_content_viewport(p, x, y)) return chg;
    int fx = 0, k = -1;
    int b = box_at(p, x, y, &fx, &k);
    if (b < 0) return chg;
    set_focus(p, b);
    p->pressed = b;
    p->press_inside = 1;
    if (p->box[b].behaviour == SLIT__B_RANGE) {
        p->drag = 3;
        range_at_x(p, port, b, p->frags[k].r, fx, e);
    }
    return 1;
}

int slit__panel_move(slit__panel *p, const slit__port *port, int x, int y, slit__event *e) {
    e->kind = 0;
    if (p->drag == 1) return slit__panel_drag(p, y);
    if (p->drag == 2) return slit__panel_hdrag(p, x);
    if (p->drag == 3 && p->pressed >= 0 && p->pressed < p->n) {
        for (int i = 0; i < p->nfrag; i++) {
            if (p->frags[i].item == p->pressed) {
                int fx = x - p->content.l + p->scroll_x;
                return range_at_x(p, port, p->pressed, p->frags[i].r, fx, e);
            }
        }
        return 0;
    }
    if ((p->drag == 4 || p->drag == 5) && p->editing >= 0) {
        int dx = x - p->edit_drag_x, dy = y - p->edit_drag_y;
        if (p->drag == 5 && p->edit_drag_mode == 8) {
            int min_h = 2 * p->m.line_h, max_h = (p->view.b - p->view.t) - p->m.line_h;
            int nh = clamp_i((p->edit_drag_start.b - p->edit_drag_start.t) - dy, min_h, max_h < min_h ? p->view.b - p->view.t : max_h);
            if (nh == p->edit_dock_h) return 0;
            p->edit_dock_h = nh;
            if (reflow(p, port) == 0 && port->edit_open) {
                slit__rect er = compute_edit_rects(p, port, &p->edit_box);
                port->edit_open(port->ctx, er, 0, 0, edit_flags_of(&p->box[p->editing]));
            }
            return 1;
        }
        p->edit_user = p->edit_drag_start;
        if (p->drag == 4) { p->edit_user.l += dx; p->edit_user.t += dy; p->edit_user.r += dx; p->edit_user.b += dy; }
        else { if (p->edit_drag_mode & 2) p->edit_user.r += dx; if (p->edit_drag_mode & 4) p->edit_user.b += dy; }
        p->edit_custom = 1;
        slit__rect er = compute_edit_rects(p, port, &p->edit_box);
        if (port->edit_open) port->edit_open(port->ctx, er, 0, 0, edit_flags_of(&p->box[p->editing]));
        return 1;
    }
    if (p->edit_btn_press) {
        int hb = edit_btn_at(p, x, y) == p->edit_btn_press ? p->edit_btn_press : 0;
        if (hb == p->edit_btn_hover) return 0;
        p->edit_btn_hover = hb;
        return 1;
    }
    if (p->pressed >= 0) {
        int ins = box_at(p, x, y, 0, 0) == p->pressed;
        if (ins == p->press_inside) return 0;
        p->press_inside = ins;
        return 1;
    }
    if (p->press_sb != SLIT__HIT_NONE || p->press_hsb != SLIT__HIT_NONE) return 0;
    return slit__panel_hover(p, x, y);
}

int slit__panel_up(slit__panel *p, const slit__port *port, int x, int y, slit__event *e) {
    e->kind = 0;
    int was_drag = p->drag, was_pressed = p->pressed, was_inside = p->press_inside;
    int was_psb = p->press_sb, was_phsb = p->press_hsb, was_btn = p->edit_btn_press;
    p->drag = 0; p->pressed = -1; p->press_inside = 0;
    p->press_sb = SLIT__HIT_NONE; p->press_hsb = SLIT__HIT_NONE;
    p->edit_drag_mode = 0; p->edit_btn_press = 0;
    if (was_btn) {
        int on = edit_btn_at(p, x, y);
        slit__panel_hover(p, x, y);
        if (on == was_btn && p->editing >= 0) return slit__panel_edit_end(p, port, was_btn == 1, e);
        return 1;
    }
    slit__panel_hover(p, x, y);
    if (was_drag || was_psb != SLIT__HIT_NONE || was_phsb != SLIT__HIT_NONE) return 1;
    if (was_pressed < 0) return 0;
    if (!was_inside) return 1;
    int fx = 0, k = -1;
    int b = box_at(p, x, y, &fx, &k);
    if (b != was_pressed) return 1;
    slit__box *bx = &p->box[b];
    if (bx->behaviour == SLIT__B_PICK && bx->form == SLIT__PICK_CHOICE)
        return step(p, b, fx < p->frags[k].r.l + (p->frags[k].r.r - p->frags[k].r.l) / 3 ? -1 : 1, 1u, 0, e);
    return activate(p, port, b, e);
}

int slit__panel_click(slit__panel *p, const slit__port *port, int x, int y, slit__event *e) {
    e->kind = 0;
    p->show_keys = 0;
    if (p->capturing >= 0) { slit__panel_capture_cancel(p); return 1; }
    if (p->editing >= 0) {                       /* header buttons act on click; outside commits */
        int btn = edit_btn_at(p, x, y);
        if (btn) return slit__panel_edit_end(p, port, btn == 1, e);
        slit__rect er = is_inline_edit(p, p->editing) ? p->edit_box : p->edit_area;
        if (slit__rect_has(er, x, y)) return 0;
        if (leave_by_click(p, port, x, y, e)) return 1;
    }
    int sb_r = sb_hit_act(p, x, y, 0);
    if (sb_r >= 0) return sb_r;
    int fx = 0, k = -1;
    int b = box_at(p, x, y, &fx, &k);
    if (b < 0) return 0;
    set_focus(p, b);
    slit__box *bx = &p->box[b];
    slit__rect r = p->frags[k].r;
    if (bx->behaviour == SLIT__B_PICK && bx->form == SLIT__PICK_CHOICE)   /* the left third steps back */
        return step(p, b, fx < r.l + (r.r - r.l) / 3 ? -1 : 1, 1u, 0, e);
    if (bx->behaviour == SLIT__B_RANGE) {        /* the cell under x: filled through it; '[' is min */
        range_at_x(p, port, b, r, fx, e);
        return 1;
    }
    return activate(p, port, b, e);
}

static int drag_axis(int span, int delta, int total, int vis) {
    int max_v = total - vis;
    int nv = (span <= 0 || max_v <= 0 || delta <= 0) ? 0
           : delta >= span ? max_v : (int)slit__scale_u32((unsigned)delta, (unsigned)max_v, (unsigned)span, 1);
    return slit__scroll_clamp(nv, total, vis);
}

int slit__panel_drag(slit__panel *p, int y) {
    if (p->drag != 1 || !p->has_bar) return 0;
    int nt = drag_axis((p->sb.track.b - p->sb.track.t) - (p->sb.thumb.b - p->sb.thumb.t),
                       y - p->drag_off - p->sb.track.t, p->lines, p->visible);
    return nt == p->top ? 0 : scroll(p, nt);
}

int slit__panel_hdrag(slit__panel *p, int x) {
    if (p->drag != 2 || !p->has_hbar) return 0;
    int nx = drag_axis((p->hsb.track.r - p->hsb.track.l) - (p->hsb.thumb.r - p->hsb.thumb.l),
                       x - p->drag_off - p->hsb.track.l, p->content_w, p->view_w);
    return nx == p->scroll_x ? 0 : hscroll(p, nx);
}

void slit__panel_drag_end(slit__panel *p) { slit__panel_cancel_press(p); }

int slit__panel_wheel(slit__panel *p, int notches) {
    if (p->editing >= 0 || p->visible <= 0 || p->lines <= p->visible) return 0;
    notches = clamp_i(notches, -100000, 100000);
    return scroll(p, p->top - (p->visible < 3 ? p->visible : 3) * notches);
}

int slit__panel_hwheel(slit__panel *p, int notches) {
    if (p->editing >= 0 || p->content_w <= p->view_w || p->view_w <= 0) return 0;
    notches = clamp_i(notches, -100000, 100000);
    return hscroll(p, p->scroll_x + notches * 2 * hstep_px(p));
}
