/* L2 panel: layout, paint and the router over boxes (RFC-0002, RFC-0001 D3, D6, D7). */
#include "panel.h"

static void clear_edit_chrome(slit__panel *p) {
    slit__rect z = { 0, 0, 0, 0 };
    p->edit_hdr = z; p->edit_ok = z; p->edit_cancel = z; p->edit_grip = z;
    p->edit_btn_hover = 0; p->edit_btn_press = 0;
}

void slit__panel_init(slit__panel *p) {
    p->top = 0; p->visible = 0; p->has_bar = 0; p->has_hbar = 0; p->nfrag = 0; p->lines = 0;
    p->scroll_x = 0; p->content_w = 0; p->view_w = 0;
    p->edit_box = (slit__rect){ 0, 0, 0, 0 };
    p->edit_user = (slit__rect){ 0, 0, 0, 0 };
    p->edit_drag_start = (slit__rect){ 0, 0, 0, 0 };
    p->focus = -1; p->fid = p->findex = 0;
    p->editing = -1; p->eid = p->eindex = 0;
    p->capturing = -1; p->cid = p->cindex = 0; p->cap_pending_mod = 0; p->cap_text[0] = 0;
    p->edit_custom = 0; p->edit_dock_h = 0;
    p->edit_drag_mode = p->edit_drag_x = p->edit_drag_y = 0;
    clear_edit_chrome(p);
    p->drag = p->drag_off = 0;
    p->hover = -1; p->hover_sb = SLIT__HIT_NONE; p->hover_hsb = SLIT__HIT_NONE;
    p->pressed = -1; p->press_inside = 0; p->press_sb = SLIT__HIT_NONE; p->press_hsb = SLIT__HIT_NONE;
    p->show_keys = 0;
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
/* The next focusable box from b in direction d (1 or -1), wrapping; -1 if there is none. */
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
    int need_v = p->bar_w > 0 && p->visible > 0 && p->lines > p->visible;
    int need_h = p->bar_w > 0 && p->view_w > 0 && p->content_w > p->view_w;
    slit__rect vrect = p->content;
    if (need_h) vrect.b -= p->bar_w;
    slit__rect hrect = p->content;
    if (need_v) hrect.r -= p->bar_w;
    p->has_bar = (need_v && vrect.b > vrect.t)
                 ? slit__scrollbar_layout(vrect, p->bar_w, p->arrow_h, p->min_thumb, p->lines, p->visible, p->top, &p->sb)
                 : 0;
    p->has_hbar = (need_h && hrect.r > hrect.l)
                  ? slit__hscrollbar_layout(hrect, p->bar_w, p->arrow_h, p->min_thumb, p->content_w, p->view_w, p->scroll_x, &p->hsb)
                  : 0;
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
           ((b->flags & SLIT__BF_EDIT_NOWRAP) ? SLIT__EDIT_NOWRAP : 0u);
}
static int edit_vpad(const slit__panel *p) { return p->ring > 0 ? p->ring : 2; }

static int wlen(const wchar_t *s);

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
            int min_w = (p->m.cell > 0 ? p->m.cell : 8) * 12;
            if (min_w < 120) min_w = 120;
            if (min_w > bw) min_w = bw;
            int min_h = 3 * hdr_h;
            if (min_h > bh) min_h = bh;
            if (p->edit_custom) {
                outer = p->edit_user;
            } else {
                int ml = p->multi_lines > 1 ? p->multi_lines : 6;
                int mh = ml * hdr_h;
                slit__rect br;
                if (slit__panel_box_rect(p, b, &br)) {
                    outer.l = br.l < bounds.l ? bounds.l : br.l;
                    outer.r = (p->box[b].width > 0 && br.r - br.l >= 80) ? br.r : bounds.r;
                    if (outer.r > bounds.r) outer.r = bounds.r;
                    if (outer.r - outer.l < min_w) outer.r = outer.l + min_w;
                    outer.t = br.t;
                    outer.b = outer.t + mh;
                } else {
                    outer = (slit__rect){ bounds.l, bounds.t, bounds.r, bounds.t + mh };
                }
            }
            int ow = outer.r - outer.l, oh = outer.b - outer.t;
            if (ow < min_w) ow = min_w;
            if (ow > bw) ow = bw;
            if (oh < min_h) oh = min_h;
            if (oh > bh) oh = bh;
            if (outer.l < bounds.l) outer.l = bounds.l;
            if (outer.l + ow > bounds.r) outer.l = bounds.r - ow;
            if (outer.l < bounds.l) outer.l = bounds.l;
            if (outer.t < bounds.t) outer.t = bounds.t;
            if (outer.t + oh > bounds.b) outer.t = bounds.b - oh;
            if (outer.t < bounds.t) outer.t = bounds.t;
            outer.r = outer.l + ow; outer.b = outer.t + oh;
            if (p->edit_custom) p->edit_user = outer;
            slit__rect inner = { outer.l + vp, outer.t + vp, outer.r - vp, outer.b - vp };
            if (inner.b - inner.t >= 2 * hdr_h) {
                p->edit_hdr = (slit__rect){ inner.l, inner.t, inner.r, inner.t + hdr_h };
                int bw_btn = hdr_h + 4;
                if (bw_btn > (inner.r - inner.l) / 3) bw_btn = (inner.r - inner.l) / 3;
                if (bw_btn >= 12) {
                    p->edit_cancel = (slit__rect){ inner.r - bw_btn, inner.t, inner.r, inner.t + hdr_h };
                    if (inner.r - inner.l >= 2 * bw_btn + 24)
                        p->edit_ok = (slit__rect){ p->edit_cancel.l - bw_btn - 2, inner.t, p->edit_cancel.l - 2, inner.t + hdr_h };
                }
                int grip_h = (inner.b - (p->edit_hdr.b + 1) > 10 + hdr_h) ? 10 : 6;
                if (inner.b - (p->edit_hdr.b + 1) > grip_h + 8) {
                    p->edit_grip = (slit__rect){ inner.r - 14, inner.b - grip_h, inner.r, inner.b };
                    if (p->edit_grip.l < inner.l) p->edit_grip.l = inner.l;
                    r = (slit__rect){ inner.l, p->edit_hdr.b + 1, inner.r - 3, inner.b - grip_h };
                } else {
                    r = (slit__rect){ inner.l, p->edit_hdr.b + 1, inner.r, inner.b };
                }
            } else {
                r = inner;
            }
        } else {
            slit__rect br;
            if (slit__panel_box_rect(p, b, &br)) {
                int hp = vp + 2;
                if (hp > (br.r - br.l) / 4) hp = (br.r - br.l) / 4;
                outer = br;
                r = (slit__rect){ outer.l + hp, outer.t + vp, outer.r - hp, outer.b - vp };
            } else {
                outer = z; r = z;
            }
        }
    } else if (multi) {
        slit__rect inner = { outer.l + vp, outer.t + vp, outer.r - vp, outer.b - vp };
        if (inner.b - inner.t >= 2 * hdr_h) {
            p->edit_hdr = (slit__rect){ inner.l, inner.t, inner.r, inner.t + hdr_h };
            int bw_btn = hdr_h + 4;
            if (bw_btn > (inner.r - inner.l) / 3) bw_btn = (inner.r - inner.l) / 3;
            if (bw_btn >= 12) {
                p->edit_cancel = (slit__rect){ inner.r - bw_btn, inner.t, inner.r, inner.t + hdr_h };
                if (inner.r - inner.l >= 2 * bw_btn + 24)
                    p->edit_ok = (slit__rect){ p->edit_cancel.l - bw_btn - 2, inner.t, p->edit_cancel.l - 2, inner.t + hdr_h };
            }
            r = (slit__rect){ inner.l, p->edit_hdr.b + 1, inner.r, inner.b };
        } else {
            r = (slit__rect){ outer.l + p->m.pad, outer.t + vp, outer.r - p->m.pad, outer.b - vp };
            if (b > 0 && p->box[b - 1].kind == SLIT__BOX && p->box[b - 1].behaviour == SLIT__B_NONE && p->box[b - 1].text)
                r.l += port->measure(port->ctx, p->box[b - 1].text, p->box[b - 1].len, SLIT__FONT_NORMAL, 0) + p->m.gap;
        }
    } else {
        int has_lbl = (b > 0 && p->box[b - 1].kind == SLIT__BOX && p->box[b - 1].behaviour == SLIT__B_NONE && p->box[b - 1].text);
        if (has_lbl) {
            int lbl_w = port->measure(port->ctx, p->box[b - 1].text, p->box[b - 1].len, SLIT__FONT_BOLD, 0);
            int split_x = outer.l + p->m.pad + lbl_w + p->m.gap;
            int min_in = outer.r - outer.l >= 80 ? 40 : (outer.r - outer.l) / 2;
            if (split_x > outer.r - min_in) split_x = outer.r - min_in;
            if (split_x < outer.l) split_x = outer.l;
            outer = (slit__rect){ split_x, outer.t, outer.r, outer.b };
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
        int min_h = 2 * p->m.line_h;
        int max_h = vh - p->m.line_h;
        if (max_h < min_h) max_h = vh;
        h = p->edit_dock_h;
        if (h < min_h) h = min_h;
        if (h > max_h) h = max_h;
    }
    if (h > vh) h = vh;
    if (h < 0) h = 0;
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
    case SLIT__B_TOGGLE:
        return glyph_label_w(p, port, b, font, SLIT__G_ON, SLIT__G_OFF);
    case SLIT__B_PICK:
        if (b->form == SLIT__PICK_RADIO)
            return glyph_label_w(p, port, b, font, SLIT__G_RADIO_ON, SLIT__G_RADIO_OFF);
        if (b->form == SLIT__PICK_CHOICE && b->choices && b->max >= b->min) {
            const wchar_t *gp = slit__glyph(p->unicode, SLIT__G_PREV);
            const wchar_t *gn = slit__glyph(p->unicode, SLIT__G_NEXT);
            int pw = port->measure(port->ctx, gp, wlen(gp), font, 0) + port->measure(port->ctx, gn, wlen(gn), font, 0);
            int mc = 0;
            unsigned count = (unsigned)b->max - (unsigned)b->min;
            if (count > 4096u) count = 4096u;
            for (unsigned k = 0; k <= count; k++) {
                const wchar_t *c = b->choices[k];
                int cw = c ? port->measure(port->ctx, c, wlen(c), font, 0) : 0;
                if (cw > mc) mc = cw;
            }
            return pw + mc + 2 * p->m.pad;
        }
        return 0;
    case SLIT__B_RANGE: {
        int cg = max_glyph_w(port, p->unicode, SLIT__G_FULL, SLIT__G_EMPTY, font, 0);
        int sw = port->measure(port->ctx, L" ", 1, font, 0);
        int dw = 0;
        for (wchar_t d = L'0'; d <= L'9'; d++) {
            int w = port->measure(port->ctx, &d, 1, font, 0);
            if (w > dw) dw = w;
        }
        int nmin = int_chars(b->min), nmax = int_chars(b->max), nd = nmin > nmax ? nmin : nmax;
        int nw = nd * dw;
        if (b->min < 0 || b->max < 0) {
            int mw = port->measure(port->ctx, L"-", 1, font, 0);
            if (mw > dw) nw += mw - dw;
        }
        return 10 * cg + sw + nw + 2 * p->m.pad;
    }
    case SLIT__B_EDIT:
    case SLIT__B_METER:
    case SLIT__B_CAPTURE:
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
                    it->key = k;
                    it->key_explicit = 1;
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
        unsigned char c = (unsigned char)auto_keys[ak++];
        p->items[i].key = c;
        key_mark(&used_num, &used_alpha, c);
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
    for (int i = 0; i < p->n; i++) {
        const slit__box *b = &p->box[i];
        slit__item *it = &p->items[i];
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
    port->fill(port->ctx, (slit__rect){ r.l, r.t, r.r, r.t + w }, rgb);
    port->fill(port->ctx, (slit__rect){ r.l, r.b - w, r.r, r.b }, rgb);
    port->fill(port->ctx, (slit__rect){ r.l, r.t + w, r.l + w, r.b - w }, rgb);
    port->fill(port->ctx, (slit__rect){ r.r - w, r.t + w, r.r, r.b - w }, rgb);
}

/* Draws a geometric triangle centered in r: dir 0=up, 1=down, 2=left, 3=right. */
static void draw_arrow(const slit__port *port, slit__rect r, int dir, unsigned rgb) {
    int rw = r.r - r.l, rh = r.b - r.t;
    int h = (rw < rh ? rw : rh) / 4;
    if (h < 3) h = 3;
    if (h > 7) h = 7;
    int need_w = dir < 2 ? 2 * h - 1 : h;
    int need_h = dir < 2 ? h : 2 * h - 1;
    if (rw < need_w || rh < need_h) return;
    if (dir < 2) {
        int cx = (r.l + r.r) / 2, top = r.t + (rh - h) / 2;
        for (int row = 0; row < h; row++) {
            int span = dir == 0 ? row : (h - 1 - row);
            port->fill(port->ctx, (slit__rect){ cx - span, top + row, cx + span + 1, top + row + 1 }, rgb);
        }
    } else {
        int cy = (r.t + r.b) / 2, left = r.l + (rw - h) / 2;
        for (int col = 0; col < h; col++) {
            int span = dir == 2 ? col : (h - 1 - col);
            port->fill(port->ctx, (slit__rect){ left + col, cy - span, left + col + 1, cy + span + 1 }, rgb);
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
    port->fill(port->ctx, (slit__rect){ p->edit_hdr.l, p->edit_hdr.b, p->edit_hdr.r, p->edit_hdr.b + 1 }, k->c[SLIT__C_LINE]);
    int b = p->editing;
    const wchar_t *lbl = L"Edit"; int llen = 4;
    if (b > 0 && p->box[b - 1].kind == SLIT__BOX && p->box[b - 1].behaviour == SLIT__B_NONE && p->box[b - 1].text) {
        lbl = p->box[b - 1].text; llen = p->box[b - 1].len;
    }
    int right_lim = p->edit_ok.r > p->edit_ok.l ? p->edit_ok.l :
                    (p->edit_cancel.r > p->edit_cancel.l ? p->edit_cancel.l : p->edit_hdr.r);
    slit__rect lr = { p->edit_hdr.l + p->m.pad, p->edit_hdr.t, right_lim - p->m.gap, p->edit_hdr.b };
    if (lr.r > lr.l)
        port->text(port->ctx, lr, lbl, llen, SLIT__FONT_BOLD, k->c[SLIT__C_FG], SLIT__TEXT_ELLIPSIS);
    paint_edit_btn(port, p->edit_ok, p->unicode ? L"\x2713" : L"OK", p->edit_btn_press == 1, p->edit_btn_hover == 1 && !p->edit_btn_press, 0, k);
    paint_edit_btn(port, p->edit_cancel, p->unicode ? L"\x00D7" : L"X", p->edit_btn_press == 2, p->edit_btn_hover == 2 && !p->edit_btn_press, 1, k);
    if (inl && p->edit_grip.r > p->edit_grip.l && p->edit_grip.b > p->edit_grip.t) {
        slit__rect strip = { p->edit_hdr.l, p->edit_grip.t, p->edit_hdr.r, p->edit_grip.b };
        port->fill(port->ctx, strip, k->c[SLIT__C_BG2]);
        port->fill(port->ctx, (slit__rect){ strip.l, strip.t, strip.r, strip.t + 1 }, k->c[SLIT__C_BG3]);
        int gx = p->edit_grip.r - 3, gy = p->edit_grip.b - 3;
        for (int s = 0; s < 3; s++) {
            int len = 3 + s * 3;
            port->fill(port->ctx, (slit__rect){ gx - len, gy - s * 2 - 1, gx - s * 2, gy - s * 2 }, k->c[SLIT__C_LINE]);
        }
    }
}
static void paint_arrow_btn(const slit__port *port, slit__rect r, int dir, int active, int hovered, const slit__look *k) {
    unsigned bg = k->c[active ? SLIT__C_ACCENT : hovered ? SLIT__C_SELECT : SLIT__C_BG3];
    unsigned fg = k->c[active ? SLIT__C_ON_ACCENT : SLIT__C_FG];
    port->fill(port->ctx, r, bg);
    draw_arrow(port, r, dir, fg);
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
        int focusable = slit__box_focusable(b);
        int is_press = focusable && f->item == p->pressed && p->press_inside;
        int is_hover = focusable && f->item == p->hover && p->pressed < 0;
        int is_key = (b->behaviour == SLIT__B_NONE && (b->style & 0x0F) == SLIT__S_KEY);
        int is_choice = (b->behaviour == SLIT__B_PICK && b->form == SLIT__PICK_CHOICE);
        int is_tab = (b->behaviour == SLIT__B_PICK && b->form == SLIT__PICK_TAB);
        int styled = b->behaviour == SLIT__B_PRESS || b->behaviour == SLIT__B_EDIT ||
                     b->behaviour == SLIT__B_METER || b->behaviour == SLIT__B_CAPTURE ||
                     is_choice || is_tab || (b->flags & SLIT__BF_RGB) || is_key;
        int is_menu_row = (p->framed && b->behaviour == SLIT__B_PRESS);
        int vy = (!is_menu_row && styled && (r.b - r.t) >= 21) ? ((r.b - r.t) >= 24 ? 2 : 1) : 0;
        slit__rect br = { r.l, r.t + vy, r.r, r.b - vy };
        unsigned st = (f->item == p->focus ? SLIT__ST_FOCUS : 0) |
                      (is_press ? SLIT__ST_PRESSED : is_hover ? SLIT__ST_HOVER : 0);
        slit__paint s = slit__box_paint(b, st, k);
        if (b->behaviour == SLIT__B_CAPTURE && f->item == p->capturing) {
            s.has_fill = 1; s.fill = k->c[SLIT__C_EDIT_BG]; s.fg = k->c[SLIT__C_FG];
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
        int is_toggle_radio = (b->behaviour == SLIT__B_TOGGLE || (b->behaviour == SLIT__B_PICK && b->form == SLIT__PICK_RADIO));
        int ul_l = 0, ul_r = 0;
        if (single && af == 0 && is_toggle_radio) {
            int g1 = b->behaviour == SLIT__B_TOGGLE ? SLIT__G_ON : SLIT__G_RADIO_ON;
            int g2 = b->behaviour == SLIT__B_TOGGLE ? SLIT__G_OFF : SLIT__G_RADIO_OFF;
            int gw = max_glyph_w(port, p->unicode, g1, g2, s.font, 0);
            const wchar_t *g = slit__glyph(p->unicode, b->value ? g1 : g2);
            unsigned gc = k->c[(b->flags & SLIT__BF_DISABLED) ? SLIT__C_LINE : b->value ? SLIT__C_ACCENT : SLIT__C_LINE];
            int x = tr.l + p->m.pad;
            port->text(port->ctx, (slit__rect){ x, tr.t, x + gw, tr.b }, g, wlen(g), s.font, gc, SLIT__TEXT_CENTER);
            ul_l = x;
            ul_r = x + gw;
            if (b->text && b->len > 0) {
                int sw = port->measure(port->ctx, L" ", 1, s.font, 0);
                int tx = x + gw + sw;
                port->text(port->ctx, (slit__rect){ tx, tr.t, tr.r - p->m.pad, tr.b },
                           b->text, b->len, s.font, s.fg, tflags);
                int tw = port->measure(port->ctx, b->text, b->len, s.font, 0);
                ul_r = tx + tw;
            }
            if (ul_r > tr.r - p->m.pad) ul_r = tr.r - p->m.pad;
            drawn = 1;
        } else if (single && is_choice) {
            const wchar_t *ct = (b->choices && b->max >= b->min && b->value >= b->min && b->value <= b->max)
                                ? b->choices[(unsigned)b->value - (unsigned)b->min] : L"";
            int cw = (br.b - br.t) >= 16 ? (br.b - br.t) : 16;
            if (cw > (br.r - br.l) / 3) cw = (br.r - br.l) / 3;
            slit__rect text_r = { tr.l + p->m.pad, tr.t, tr.r - cw - 2, tr.b };
            if (text_r.r < text_r.l) text_r.r = text_r.l;
            port->text(port->ctx, text_r, ct, wlen(ct), s.font, s.fg, tflags);
            if (cw >= 10) {
                slit__rect ar = { br.r - cw, br.t, br.r, br.b };
                port->fill(port->ctx, (slit__rect){ ar.l, br.t + 3, ar.l + 1, br.b - 3 }, k->c[SLIT__C_BG3]);
                draw_arrow(port, ar, 1, s.fg);
            }
            drawn = 1;
        } else if (single && b->behaviour == SLIT__B_RANGE) {
            int cg = max_glyph_w(port, p->unicode, SLIT__G_FULL, SLIT__G_EMPTY, s.font, 0);
            int full = slit__range_full(b->value, b->min, b->max);
            int x = tr.l + p->m.pad;
            unsigned cf = k->c[(b->flags & SLIT__BF_DISABLED) ? SLIT__C_LINE : SLIT__C_ACCENT];
            unsigned ce = k->c[(b->flags & SLIT__BF_DISABLED) ? SLIT__C_BG3 : SLIT__C_LINE];
            for (int j = 0; j < 10; j++, x += cg)
                port->text(port->ctx, (slit__rect){ x, tr.t, x + cg, tr.b },
                           slit__glyph(p->unicode, j < full ? SLIT__G_FULL : SLIT__G_EMPTY), 1, s.font,
                           j < full ? cf : ce, SLIT__TEXT_CENTER);
            if (it->len > 10)
                port->text(port->ctx, (slit__rect){ x, tr.t, tr.r - p->m.pad, tr.b },
                           it->text + 10, it->len - 10, s.font, s.fg, b->width > 0 ? SLIT__TEXT_ELLIPSIS : 0);
            drawn = 1;
        } else if (single && b->behaviour == SLIT__B_METER) {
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
            if (it->len > 0 && mt.r > mt.l)
                port->text(port->ctx, mt, it->text, it->len, s.font, s.fg, tflags);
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
                        port->text(port->ctx, mt, it->text, it->len, s.font, fill_fg, tflags);
                        port->clip(port->ctx, 0);
                        port->clip(port->ctx, &p->content);
                    }
                }
            }
            ring(port, br, 1, k->c[SLIT__C_LINE]);
            drawn = 1;
        }
        if (!drawn) {
            port->text(port->ctx, (slit__rect){ tr.l + p->m.pad, tr.t, tr.r - p->m.pad, tr.b }, it->text + f->start, f->len,
                       s.font, s.fg, tflags);
            if (is_toggle_radio) {
                int tw = port->measure(port->ctx, it->text + f->start, f->len, s.font, 0);
                int avail = (tr.r - p->m.pad) - (tr.l + p->m.pad);
                if (avail < 0) avail = 0;
                if (tw > avail) tw = avail;
                if (af == SLIT__TEXT_CENTER) ul_l = tr.l + p->m.pad + (avail - tw) / 2;
                else if (af == SLIT__TEXT_RIGHT) ul_l = (tr.r - p->m.pad) - tw;
                else ul_l = tr.l + p->m.pad;
                ul_r = ul_l + tw;
            }
        }
        if (is_press) ring(port, br, p->ring, k->c[SLIT__C_ACCENT]);
        else if ((st & SLIT__ST_FOCUS) || (b->behaviour == SLIT__B_CAPTURE && f->item == p->capturing))
            ring(port, br, p->ring, k->c[SLIT__C_RING]);
        else if (is_hover) {
            if (!is_menu_row) ring(port, br, 1, k->c[SLIT__C_LINE]);
            int uh = p->ring > 2 ? p->ring : 2;
            if (uh > br.b - br.t) uh = br.b - br.t;
            port->fill(port->ctx, (slit__rect){ br.l, br.b - uh, br.r, br.b },
                       k->c[(b->flags & SLIT__BF_DEFAULT) ? SLIT__C_RING : SLIT__C_ACCENT]);
        } else if (is_menu_row) {
            if (!(b->flags & SLIT__BF_DEFAULT) && f->line + 1 < p->lines && br.b > br.t + 1)
                port->fill(port->ctx, (slit__rect){ br.l, br.b - 1, br.r, br.b }, k->c[SLIT__C_BG3]);
        } else if (is_tab) {
            int th = b->value ? (p->ring > 2 ? p->ring : 3) : 1;
            if (th > br.b - br.t) th = br.b - br.t;
            port->fill(port->ctx, (slit__rect){ br.l, br.b - th, br.r, br.b }, k->c[b->value ? SLIT__C_ACCENT : SLIT__C_BG3]);
        } else if (is_choice || b->behaviour == SLIT__B_EDIT || is_key ||
                   (b->behaviour == SLIT__B_PRESS && !(b->flags & SLIT__BF_DEFAULT))) {
            ring(port, br, 1, k->c[SLIT__C_LINE]);
            if (b->behaviour == SLIT__B_EDIT && br.b - br.t >= 4)
                port->fill(port->ctx, (slit__rect){ br.l + 1, br.b - 2, br.r - 1, br.b - 1 }, k->c[SLIT__C_LINE]);
        } else if (b->behaviour == SLIT__B_NONE && (b->style & 0x0F) == SLIT__S_HEADING && r.b > r.t + 2) {
            port->fill(port->ctx, (slit__rect){ r.l, r.b - 1, r.r, r.b }, k->c[SLIT__C_BG3]);
        } else if (is_toggle_radio && !(b->flags & SLIT__BF_DISABLED) && b->text && b->len > 0 &&
                   ul_r > ul_l && br.b > br.t + 2) {
            int uy = br.b - br.t >= 4 ? br.b - 2 : br.b - 1;
            port->fill(port->ctx, (slit__rect){ ul_l, uy, ul_r, uy + 1 }, k->c[SLIT__C_ACCENT]);
        }
        if (hints && f->start == 0 && it->key && focusable) {
            int kh = (br.b - br.t) - 2;
            int min_kw = p->m.cell > 0 ? p->m.cell + 4 : (p->m.line_h * 2) / 3;
            if (kh > min_kw) kh = min_kw;
            if (kh < 10) kh = br.b - br.t;
            int kw = kh;
            if (kw > br.r - br.l) kw = br.r - br.l;
            if (kw > 0 && kh > 0) {
                int bt = br.t + ((br.b - br.t) - kh) / 2;
                slit__rect kr = { br.l + 1, bt, br.l + 1 + kw, bt + kh };
                if (kr.r > br.r) kr.r = br.r;
                wchar_t kc = (wchar_t)it->key;
                port->fill(port->ctx, kr, k->c[(b->flags & SLIT__BF_DEFAULT) ? SLIT__C_RING : SLIT__C_ACCENT]);
                port->text(port->ctx, kr, &kc, 1, SLIT__FONT_KEY, k->c[SLIT__C_ON_ACCENT], SLIT__TEXT_CENTER);
            }
        }
    }
    if (port->clip) port->clip(port->ctx, 0);
    if (p->has_bar) {
        int ins = p->bar_w >= 24 ? 4 : 3;
        if (p->sb.track.b > p->sb.track.t) port->fill(port->ctx, p->sb.track, k->c[SLIT__C_BG2]);
        port->fill(port->ctx, (slit__rect){ p->sb.bar.l, p->sb.bar.t, p->sb.bar.l + 1, p->sb.bar.b }, k->c[SLIT__C_BG3]);
        slit__rect th = p->sb.thumb;
        if (th.b > th.t) {
            if (th.r - th.l > 2 * ins + 2 && th.b - th.t > 2) { th.l += ins; th.r -= ins; }
            unsigned thc = k->c[p->drag == 1 ? SLIT__C_FG : (p->pressed < 0 && !p->drag && p->hover_sb == SLIT__HIT_THUMB ? SLIT__C_ACCENT : SLIT__C_LINE)];
            port->fill(port->ctx, th, thc);
        }
        int idle = p->pressed < 0 && !p->drag;
        paint_arrow_btn(port, p->sb.up, 0, p->press_sb == SLIT__HIT_UP, idle && p->hover_sb == SLIT__HIT_UP, k);
        paint_arrow_btn(port, p->sb.down, 1, p->press_sb == SLIT__HIT_DOWN, idle && p->hover_sb == SLIT__HIT_DOWN, k);
        if (p->sb.up.b > p->sb.up.t)
            port->fill(port->ctx, (slit__rect){ p->sb.up.l, p->sb.up.b - 1, p->sb.up.r, p->sb.up.b }, k->c[SLIT__C_BG2]);
    }
    if (p->has_hbar) {
        int ins = p->bar_w >= 24 ? 4 : 3;
        if (p->hsb.track.r > p->hsb.track.l) port->fill(port->ctx, p->hsb.track, k->c[SLIT__C_BG2]);
        port->fill(port->ctx, (slit__rect){ p->hsb.bar.l, p->hsb.bar.t, p->hsb.bar.r, p->hsb.bar.t + 1 }, k->c[SLIT__C_BG3]);
        slit__rect th = p->hsb.thumb;
        if (th.r > th.l) {
            if (th.b - th.t > 2 * ins + 2 && th.r - th.l > 2) { th.t += ins; th.b -= ins; }
            unsigned thc = k->c[p->drag == 2 ? SLIT__C_FG : (p->pressed < 0 && !p->drag && p->hover_hsb == SLIT__HIT_THUMB ? SLIT__C_ACCENT : SLIT__C_LINE)];
            port->fill(port->ctx, th, thc);
        }
        int idle = p->pressed < 0 && !p->drag;
        paint_arrow_btn(port, p->hsb.left, 2, p->press_hsb == SLIT__HIT_UP, idle && p->hover_hsb == SLIT__HIT_UP, k);
        paint_arrow_btn(port, p->hsb.right, 3, p->press_hsb == SLIT__HIT_DOWN, idle && p->hover_hsb == SLIT__HIT_DOWN, k);
        if (p->hsb.left.r > p->hsb.left.l)
            port->fill(port->ctx, (slit__rect){ p->hsb.left.r - 1, p->hsb.left.t, p->hsb.left.r, p->hsb.left.b }, k->c[SLIT__C_BG2]);
    }
    if (p->has_bar && p->has_hbar)
        port->fill(port->ctx, (slit__rect){ p->sb.bar.l, p->hsb.bar.t, p->content.r, p->content.b }, k->c[SLIT__C_BG2]);
    if (p->editing >= 0 && is_inline_edit(p, p->editing) &&
        p->edit_box.r > p->edit_box.l && p->edit_box.b > p->edit_box.t) {
        port->fill(port->ctx, p->edit_box, k->c[SLIT__C_EDIT_BG]);
        paint_edit_chrome(p, port, k, 1);
        ring(port, p->edit_box, p->ring, k->c[SLIT__C_RING]);
    }
    if (p->edit_area.b > p->edit_area.t) {
        int active = p->editing >= 0 && !is_inline_edit(p, p->editing);
        int multiline_dock = active && p->edit_hdr.r > p->edit_hdr.l;
        int vp = edit_vpad(p);
        if (multiline_dock) {
            port->fill(port->ctx, p->edit_area, k->c[SLIT__C_EDIT_BG]);
            paint_edit_chrome(p, port, k, 0);
            ring(port, p->edit_area, p->ring, k->c[SLIT__C_RING]);
        } else if (active) {
            port->fill(port->ctx, p->edit_area, k->c[SLIT__C_BG2]);
            port->fill(port->ctx, (slit__rect){ p->edit_area.l, p->edit_area.t, p->edit_area.r, p->edit_area.t + 1 },
                       k->c[SLIT__C_LINE]);
            slit__rect inr = (p->edit_box.r > p->edit_box.l && p->edit_box.b > p->edit_box.t) ? p->edit_box : p->edit_area;
            port->fill(port->ctx, inr, k->c[SLIT__C_EDIT_BG]);
            ring(port, inr, p->ring, k->c[SLIT__C_RING]);
            int b = p->editing;
            if (b > 0 && p->box[b - 1].kind == SLIT__BOX && p->box[b - 1].behaviour == SLIT__B_NONE &&
                p->box[b - 1].text && inr.l > p->edit_area.l + p->m.pad + p->m.gap) {
                slit__rect lt = { p->edit_area.l + p->m.pad, p->edit_area.t + vp,
                                  inr.l - p->m.gap, p->edit_area.b - vp };
                if (lt.b > lt.t && lt.r > lt.l)
                    port->text(port->ctx, lt, p->box[b - 1].text, p->box[b - 1].len,
                               SLIT__FONT_BOLD, k->c[SLIT__C_FG], SLIT__TEXT_ELLIPSIS);
            }
        } else {
            port->fill(port->ctx, p->edit_area, k->c[SLIT__C_BG2]);
            port->fill(port->ctx, (slit__rect){ p->edit_area.l, p->edit_area.t, p->edit_area.r, p->edit_area.t + 1 },
                       k->c[SLIT__C_LINE]);
            slit__rect t = { p->edit_area.l + p->m.pad, p->edit_area.t + vp,
                             p->edit_area.r - p->m.pad, p->edit_area.t + p->m.line_h - vp };
            if (t.b > p->edit_area.b - vp) t.b = p->edit_area.b - vp;
            if (t.b < t.t) t.b = t.t;
            if (p->status)
                port->text(port->ctx, t, p->status, p->status_len, SLIT__FONT_NORMAL, k->c[SLIT__C_MUTED], SLIT__TEXT_ELLIPSIS);
        }
    }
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
        if (r.l < p->content.l) r.l = p->content.l;
        if (r.t < p->content.t) r.t = p->content.t;
        if (r.r > vr) r.r = vr;
        if (r.b > vb) r.b = vb;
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

int slit__panel_edit_open(slit__panel *p, const slit__port *port, int b) {
    if (b < 0 || b >= p->n || p->box[b].behaviour != SLIT__B_EDIT || (p->box[b].flags & SLIT__BF_DISABLED)) return 0;
    if (!port->edit_open) return 0;
    int inl = is_inline_edit(p, b);
    if (!inl && p->edit_lines <= 0) return 0;
    int old_h = p->edit_area.b - p->edit_area.t;
    p->editing = b; p->eid = p->box[b].id; p->eindex = p->box[b].index;
    p->edit_custom = 0; p->edit_dock_h = 0; p->edit_drag_mode = 0;
    p->edit_user = (slit__rect){ 0, 0, 0, 0 };
    clear_edit_chrome(p);
    p->show_keys = 0; p->hover = -1; p->pressed = -1; p->press_inside = 0;
    set_focus(p, b);
    areas(p);
    if ((p->edit_area.b - p->edit_area.t) != old_h) {
        if (reflow(p, port) == 0) slit__panel_reveal(p, b);
    } else {
        if (inl) slit__panel_reveal(p, b);
        else bar(p);
    }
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
    if (commit && x->buf && x->cap > 0) {
        port->edit_text(port->ctx, x->buf, x->cap);
        *e = (slit__event){ SLIT__B_EDIT, x->id, x->index, 0, x->buf };
    }
    port->edit_close(port->ctx);
    int old_h = p->edit_area.b - p->edit_area.t;
    p->editing = -1;
    p->edit_box = (slit__rect){ 0, 0, 0, 0 };
    p->edit_user = (slit__rect){ 0, 0, 0, 0 };
    p->edit_custom = 0; p->edit_dock_h = 0; p->edit_drag_mode = 0; p->drag = 0;
    clear_edit_chrome(p);
    areas(p);
    if ((p->edit_area.b - p->edit_area.t) != old_h) reflow(p, port);
    else bar(p);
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
        for (int i = 0; i < p->n; i++)            /* radio and tab: one chosen in the group */
            if (p->box[i].behaviour == SLIT__B_PICK && p->box[i].form == x->form && p->box[i].group == x->group) p->box[i].value = 0;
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
                for (int j = 0; j < p->n; j++)
                    if (p->box[j].behaviour == SLIT__B_PICK && p->box[j].form == x->form && p->box[j].group == x->group) p->box[j].value = 0;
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
        if (vk == SLIT__K_TAB && !ctrl) { slit__panel_edit_end(p, port, 1, e); move_focus(p, (mods & SLIT__M_SHIFT) ? -1 : 1); return 1; }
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
    case SLIT__K_TAB: consumed = ctrl ? 0 : move_focus(p, (mods & SLIT__M_SHIFT) ? -1 : 1); break;
    case SLIT__K_UP: consumed = move_focus(p, -1); break;
    case SLIT__K_DOWN: consumed = move_focus(p, 1); break;
    case SLIT__K_LEFT: case SLIT__K_RIGHT: {
        int d = vk == SLIT__K_RIGHT ? 1 : -1;
        consumed = (!ctrl && x) ? step(p, f, d, (unsigned)page, 0, e) : 0;
        if (!consumed && !ctrl) consumed = move_focus(p, d);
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

int slit__panel_edit_cursor(const slit__panel *p, int x, int y) {
    if (!p || p->editing < 0 || !(p->box[p->editing].flags & SLIT__BF_MULTILINE)) return 0;
    if (p->drag == 4) return 1;
    if (p->drag == 5) {
        if (p->edit_drag_mode == 6) return 4;
        if (p->edit_drag_mode == 2) return 2;
        if (p->edit_drag_mode == 4 || p->edit_drag_mode == 8) return 3;
    }
    int rm = edit_resize_hit(p, x, y);
    if (rm == 6) return 4;
    if (rm == 2) return 2;
    if (rm == 4 || rm == 8) return 3;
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
        if (rm) {
            p->drag = 5; p->edit_drag_mode = rm; p->edit_drag_x = x; p->edit_drag_y = y;
            if (rm == 8) p->edit_drag_start = p->edit_area;
            else { p->edit_drag_start = p->edit_box; p->edit_user = p->edit_box; p->edit_custom = 1; }
            return 1;
        }
        if (inl && (p->box[p->editing].flags & SLIT__BF_MULTILINE) &&
            p->edit_hdr.r > p->edit_hdr.l && slit__rect_has(p->edit_hdr, x, y)) {
            p->drag = 4; p->edit_drag_mode = 1; p->edit_drag_x = x; p->edit_drag_y = y;
            p->edit_drag_start = p->edit_box; p->edit_user = p->edit_box; p->edit_custom = 1;
            return 1;
        }
        slit__rect er = inl ? p->edit_box : p->edit_area;
        if (slit__rect_has(er, x, y)) return chg;
        return slit__panel_edit_end(p, port, 1, e) | chg;
    }
    if (p->has_bar && slit__rect_has(p->sb.bar, x, y)) {
        switch (slit__scrollbar_hit(&p->sb, x, y)) {
        case SLIT__HIT_UP: p->press_sb = SLIT__HIT_UP; return scroll(p, p->top - 1);
        case SLIT__HIT_DOWN: p->press_sb = SLIT__HIT_DOWN; return scroll(p, p->top + 1);
        case SLIT__HIT_PAGE_UP: return scroll(p, p->top - (p->visible > 1 ? p->visible - 1 : 1));
        case SLIT__HIT_PAGE_DOWN: return scroll(p, p->top + (p->visible > 1 ? p->visible - 1 : 1));
        case SLIT__HIT_THUMB: p->drag = 1; p->drag_off = y - p->sb.thumb.t; return 1;
        }
        return 1;
    }
    if (p->has_hbar && slit__rect_has(p->hsb.bar, x, y)) {
        int st = hstep_px(p), pg = p->view_w > st ? p->view_w - st : st;
        switch (slit__hscrollbar_hit(&p->hsb, x, y)) {
        case SLIT__HIT_UP: p->press_hsb = SLIT__HIT_UP; return hscroll(p, p->scroll_x - st);
        case SLIT__HIT_DOWN: p->press_hsb = SLIT__HIT_DOWN; return hscroll(p, p->scroll_x + st);
        case SLIT__HIT_PAGE_UP: return hscroll(p, p->scroll_x - pg);
        case SLIT__HIT_PAGE_DOWN: return hscroll(p, p->scroll_x + pg);
        case SLIT__HIT_THUMB: p->drag = 2; p->drag_off = x - p->hsb.thumb.l; return 1;
        }
        return 1;
    }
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
    if (p->drag == 4 && p->editing >= 0) {
        int dx = x - p->edit_drag_x, dy = y - p->edit_drag_y;
        p->edit_user = (slit__rect){ p->edit_drag_start.l + dx, p->edit_drag_start.t + dy,
                                     p->edit_drag_start.r + dx, p->edit_drag_start.b + dy };
        p->edit_custom = 1;
        slit__rect er = compute_edit_rects(p, port, &p->edit_box);
        if (port->edit_open) port->edit_open(port->ctx, er, 0, 0, edit_flags_of(&p->box[p->editing]));
        return 1;
    }
    if (p->drag == 5 && p->editing >= 0) {
        int dx = x - p->edit_drag_x, dy = y - p->edit_drag_y;
        if (p->edit_drag_mode == 8) {
            int nh = (p->edit_drag_start.b - p->edit_drag_start.t) - dy;
            int min_h = 2 * p->m.line_h, max_h = (p->view.b - p->view.t) - p->m.line_h;
            if (max_h < min_h) max_h = p->view.b - p->view.t;
            if (nh < min_h) nh = min_h;
            if (nh > max_h) nh = max_h;
            if (nh == p->edit_dock_h) return 0;
            p->edit_dock_h = nh;
            if (reflow(p, port) == 0 && port->edit_open) {
                slit__rect er = compute_edit_rects(p, port, &p->edit_box);
                port->edit_open(port->ctx, er, 0, 0, edit_flags_of(&p->box[p->editing]));
            }
            return 1;
        }
        p->edit_user = p->edit_drag_start;
        if (p->edit_drag_mode & 2) p->edit_user.r += dx;
        if (p->edit_drag_mode & 4) p->edit_user.b += dy;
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
        return slit__panel_edit_end(p, port, 1, e);
    }
    if (p->has_bar && slit__rect_has(p->sb.bar, x, y)) {
        switch (slit__scrollbar_hit(&p->sb, x, y)) {
        case SLIT__HIT_UP: return scroll(p, p->top - 1);
        case SLIT__HIT_DOWN: return scroll(p, p->top + 1);
        case SLIT__HIT_PAGE_UP: return scroll(p, p->top - (p->visible > 1 ? p->visible - 1 : 1));
        case SLIT__HIT_PAGE_DOWN: return scroll(p, p->top + (p->visible > 1 ? p->visible - 1 : 1));
        case SLIT__HIT_THUMB: p->drag = 1; p->drag_off = y - p->sb.thumb.t; return 1;
        }
        return 1;
    }
    if (p->has_hbar && slit__rect_has(p->hsb.bar, x, y)) {
        int st = hstep_px(p), pg = p->view_w > st ? p->view_w - st : st;
        switch (slit__hscrollbar_hit(&p->hsb, x, y)) {
        case SLIT__HIT_UP: return hscroll(p, p->scroll_x - st);
        case SLIT__HIT_DOWN: return hscroll(p, p->scroll_x + st);
        case SLIT__HIT_PAGE_UP: return hscroll(p, p->scroll_x - pg);
        case SLIT__HIT_PAGE_DOWN: return hscroll(p, p->scroll_x + pg);
        case SLIT__HIT_THUMB: p->drag = 2; p->drag_off = x - p->hsb.thumb.l; return 1;
        }
        return 1;
    }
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

int slit__panel_drag(slit__panel *p, int y) {
    if (p->drag != 1 || !p->has_bar) return 0;
    int span = (p->sb.track.b - p->sb.track.t) - (p->sb.thumb.b - p->sb.thumb.t);
    int max_top = p->lines - p->visible;
    int dy = y - p->drag_off - p->sb.track.t;
    int nt = (span <= 0 || max_top <= 0 || dy <= 0) ? 0
           : dy >= span ? max_top : (int)slit__scale_u32((unsigned)dy, (unsigned)max_top, (unsigned)span, 1);
    nt = slit__scroll_clamp(nt, p->lines, p->visible);
    if (nt == p->top) return 0;
    return scroll(p, nt);
}

int slit__panel_hdrag(slit__panel *p, int x) {
    if (p->drag != 2 || !p->has_hbar) return 0;
    int span = (p->hsb.track.r - p->hsb.track.l) - (p->hsb.thumb.r - p->hsb.thumb.l);
    int max_x = p->content_w - p->view_w;
    int dx = x - p->drag_off - p->hsb.track.l;
    int nx = (span <= 0 || max_x <= 0 || dx <= 0) ? 0
           : dx >= span ? max_x : (int)slit__scale_u32((unsigned)dx, (unsigned)max_x, (unsigned)span, 1);
    nx = slit__scroll_clamp(nx, p->content_w, p->view_w);
    if (nx == p->scroll_x) return 0;
    return hscroll(p, nx);
}

void slit__panel_drag_end(slit__panel *p) { slit__panel_cancel_press(p); }

int slit__panel_wheel(slit__panel *p, int notches) {
    if (p->editing >= 0 || p->visible <= 0 || p->lines <= p->visible) return 0;
    if (notches > 100000) notches = 100000;
    if (notches < -100000) notches = -100000;
    int step = p->visible < 3 ? p->visible : 3;
    return scroll(p, p->top - step * notches);
}

int slit__panel_hwheel(slit__panel *p, int notches) {
    if (p->editing >= 0 || p->content_w <= p->view_w || p->view_w <= 0) return 0;
    if (notches > 100000) notches = 100000;
    if (notches < -100000) notches = -100000;
    int step_px = hstep_px(p);
    return hscroll(p, p->scroll_x + notches * 2 * step_px);
}
