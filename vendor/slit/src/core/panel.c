/* L2 panel: layout, paint and the router over boxes (RFC-0002, RFC-0001 D3, D6, D7). */
#include "panel.h"

void slit__panel_init(slit__panel *p) {
    p->top = 0; p->visible = 0; p->has_bar = 0; p->nfrag = 0; p->lines = 0;
    p->focus = -1; p->fid = p->findex = 0;
    p->editing = -1; p->eid = p->eindex = 0;
    p->drag = p->drag_off = 0;
}

void slit__panel_metrics(slit__panel *p, int text_h, int cell, int dpi, int touch) {
    int lh = text_h + slit__px(8, dpi);
    p->m.pad = slit__px(6, dpi);
    p->m.cell = cell;
    p->m.tab = cell > 0 ? 4 * cell : 0;
    if (touch) {
        int min_lh = slit__px(32, dpi);
        p->m.line_h = lh < min_lh ? min_lh : lh;
        p->m.gap = slit__px(8, dpi);
        p->bar_w = p->arrow_h = slit__px(32, dpi);
        p->min_thumb = slit__px(24, dpi);
    } else {
        p->m.line_h = lh;
        p->m.gap = slit__px(4, dpi);
        p->bar_w = p->arrow_h = slit__px(16, dpi);
        p->min_thumb = slit__px(12, dpi);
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
    p->has_bar = p->bar_w > 0 &&
                 slit__scrollbar_layout(p->content, p->bar_w, p->arrow_h, p->min_thumb, p->lines, p->visible, p->top, &p->sb);
}

/* The edit area's native box: after the label (the box before an EDIT box, when it is plain
 * text), padded inside the area. */
static slit__rect edit_rect(const slit__panel *p, const slit__port *port) {
    slit__rect r = slit__inset(p->edit_area, p->m.pad);
    int b = p->editing;
    if (b > 0 && p->box[b - 1].kind == SLIT__BOX && p->box[b - 1].behaviour == SLIT__B_NONE && p->box[b - 1].text)
        r.l += port->measure(port->ctx, p->box[b - 1].text, p->box[b - 1].len, SLIT__FONT_NORMAL, 0) + p->m.gap;
    if (r.l > r.r) r.l = r.r;
    return r;
}
static void areas(slit__panel *p) {
    int multi = p->editing >= 0 && (p->box[p->editing].flags & SLIT__BF_MULTILINE);
    int h = (multi && p->multi_lines > p->edit_lines ? p->multi_lines : p->edit_lines) * p->m.line_h;
    if (h > p->view.b - p->view.t) h = p->view.b - p->view.t;
    p->content = (slit__rect){ p->view.l, p->view.t, p->view.r, p->view.b - h };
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
        int ow = p->unicode ? 0 : port->measure(port->ctx, L"[", 1, font, 0);
        int cw = p->unicode ? 0 : port->measure(port->ctx, L"]", 1, font, 0);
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
        return ow + 10 * cg + cw + sw + nw + 2 * p->m.pad;
    }
    case SLIT__B_EDIT:
        if (p->m.cell > 0) {
            int cur = port->measure(port->ctx, it->text, it->len, font, 0);
            int mc = b->cap > 1 ? (b->cap - 1 < 12 ? b->cap - 1 : 12) : 8;
            int min_w = mc * p->m.cell;
            return (cur > min_w ? cur : min_w) + 2 * p->m.pad;
        }
        return 0;
    }
    return 0;
}

static int reflow(slit__panel *p, const slit__port *port) {
    areas(p);
    int full = p->content.r - p->content.l;
    if (full < 0) full = 0;
    for (int i = 0; i < p->n; i++) {
        const slit__box *b = &p->box[i];
        slit__item *it = &p->items[i];
        it->width = b->width;
        if (b->kind != SLIT__BOX || b->width > 0) continue;
        int pw = box_presize(p, port, b, it);
        if (pw <= 0) continue;
        pw = slit__align_up(pw, p->m.cell);
        if (full > 0 && pw > full) pw = full;
        it->width = pw;
    }
    p->m.width = full;
    p->nfrag = slit__flow(port, p->items, p->n, &p->m, p->frags, p->frag_cap, &p->lines);
    if (p->nfrag >= 0 && p->lines > p->visible && p->bar_w > 0) {   /* again, beside the bar */
        int nw = full - p->bar_w;
        p->m.width = nw > 0 ? nw : 0;
        for (int i = 0; i < p->n; i++)
            if (p->box[i].kind == SLIT__BOX && p->box[i].width <= 0 && p->m.width > 0 && p->items[i].width > p->m.width)
                p->items[i].width = p->m.width;
        p->nfrag = slit__flow(port, p->items, p->n, &p->m, p->frags, p->frag_cap, &p->lines);
    }
    if (p->nfrag < 0) { p->nfrag = 0; p->lines = 0; return -1; }
    bar(p);
    return 0;
}

int slit__panel_layout(slit__panel *p, const slit__port *port, slit__rect view) {
    p->view = view;
    int used = 0;
    for (int i = 0; i < p->n; i++) {
        const slit__box *b = &p->box[i];
        slit__item *it = &p->items[i];
        *it = (slit__item){ 0, 0, b->width, b->kind, 0 };
        if (b->kind != SLIT__BOX) continue;
        int k = slit__box_label(b, p->unicode, p->labels + used, p->label_cap - used);
        if (k < 0) { p->nfrag = 0; p->lines = 0; return -1; }
        it->text = p->labels + used; it->len = k;
        it->font = (unsigned char)slit__box_paint(b, 0, p->look).font;
        used += k + 1;
    }
    if (p->editing >= 0) {                       /* the edited box survives a rebuild by identity */
        p->editing = find(p, p->eid, p->eindex);
        if (p->editing < 0 && port->edit_close) port->edit_close(port->ctx);
    }
    if (reflow(p, port) < 0) return -1;
    int f = p->focus >= 0 ? find(p, p->fid, p->findex) : -1;
    if (f >= 0 && !slit__box_focusable(&p->box[f])) f = next_focus(p, f, 1);   /* now disabled: move on */
    if (f < 0) f = next_focus(p, (p->focus >= 0 ? (p->focus < p->n ? p->focus : p->n) : 0) - 1, 1);
    set_focus(p, f);
    if (p->editing >= 0 && port->edit_open)     /* move it; the text typed so far stays */
        port->edit_open(port->ctx, edit_rect(p, port), 0, 0,
                        (p->box[p->editing].flags & SLIT__BF_MULTILINE) ? SLIT__EDIT_MULTILINE : 0);
    return 0;
}

static slit__rect on_screen(const slit__panel *p, slit__rect r) {
    int dy = p->content.t - p->top * p->m.line_h;
    return (slit__rect){ r.l + p->content.l, r.t + dy, r.r + p->content.l, r.b + dy };
}
static void ring(const slit__port *port, slit__rect r, int w, unsigned rgb) {
    port->fill(port->ctx, (slit__rect){ r.l, r.t, r.r, r.t + w }, rgb);
    port->fill(port->ctx, (slit__rect){ r.l, r.b - w, r.r, r.b }, rgb);
    port->fill(port->ctx, (slit__rect){ r.l, r.t + w, r.l + w, r.b - w }, rgb);
    port->fill(port->ctx, (slit__rect){ r.r - w, r.t + w, r.r, r.b - w }, rgb);
}

void slit__panel_paint(const slit__panel *p, const slit__port *port) {
    const slit__look *k = p->look;
    port->fill(port->ctx, p->content, k->c[SLIT__C_BG]);
    if (port->clip) port->clip(port->ctx, &p->content);
    for (int i = 0; i < p->nfrag; i++) {
        const slit__frag *f = &p->frags[i];
        if (f->line < p->top || f->line >= p->top + p->visible) continue;
        const slit__box *b = &p->box[f->item];
        if (b->kind != SLIT__BOX) continue;
        slit__rect r = on_screen(p, f->r);
        unsigned st = (f->item == p->focus ? SLIT__ST_FOCUS : 0);
        slit__paint s = slit__box_paint(b, st, k);
        if (s.has_fill) port->fill(port->ctx, r, s.fill);
        const slit__item *it = &p->items[f->item];
        int single = (f->start == 0 && f->len == it->len), drawn = 0;
        if (single && (b->behaviour == SLIT__B_TOGGLE || (b->behaviour == SLIT__B_PICK && b->form == SLIT__PICK_RADIO))
            && b->text && b->len > 0) {
            int g1 = b->behaviour == SLIT__B_TOGGLE ? SLIT__G_ON : SLIT__G_RADIO_ON;
            int g2 = b->behaviour == SLIT__B_TOGGLE ? SLIT__G_OFF : SLIT__G_RADIO_OFF;
            int same = 1, gw = max_glyph_w(port, p->unicode, g1, g2, s.font, &same);
            if (!same) {
                const wchar_t *g = slit__glyph(p->unicode, b->value ? g1 : g2);
                int x = r.l + p->m.pad, sw = port->measure(port->ctx, L" ", 1, s.font, 0);
                port->text(port->ctx, (slit__rect){ x, r.t, x + gw, r.b }, g, wlen(g), s.font, s.fg, SLIT__TEXT_CENTER);
                port->text(port->ctx, (slit__rect){ x + gw + sw, r.t, r.r - p->m.pad, r.b },
                           b->text, b->len, s.font, s.fg, b->width > 0 ? SLIT__TEXT_ELLIPSIS : 0);
                drawn = 1;
            }
        } else if (single && b->behaviour == SLIT__B_RANGE) {
            int same = 1, cg = max_glyph_w(port, p->unicode, SLIT__G_FULL, SLIT__G_EMPTY, s.font, &same);
            if (!same) {
                int full = slit__range_full(b->value, b->min, b->max);
                int x = r.l + p->m.pad;
                int ow = p->unicode ? 0 : port->measure(port->ctx, L"[", 1, s.font, 0);
                int cw = p->unicode ? 0 : port->measure(port->ctx, L"]", 1, s.font, 0);
                if (!p->unicode) { port->text(port->ctx, (slit__rect){ x, r.t, x + ow, r.b }, L"[", 1, s.font, s.fg, 0); x += ow; }
                for (int j = 0; j < 10; j++, x += cg)
                    port->text(port->ctx, (slit__rect){ x, r.t, x + cg, r.b },
                               slit__glyph(p->unicode, j < full ? SLIT__G_FULL : SLIT__G_EMPTY), 1, s.font, s.fg, SLIT__TEXT_CENTER);
                if (!p->unicode) { port->text(port->ctx, (slit__rect){ x, r.t, x + cw, r.b }, L"]", 1, s.font, s.fg, 0); x += cw; }
                int off = p->unicode ? 10 : 12;
                if (it->len > off)
                    port->text(port->ctx, (slit__rect){ x, r.t, r.r - p->m.pad, r.b },
                               it->text + off, it->len - off, s.font, s.fg, b->width > 0 ? SLIT__TEXT_ELLIPSIS : 0);
                drawn = 1;
            }
        }
        if (!drawn)
            port->text(port->ctx, (slit__rect){ r.l + p->m.pad, r.t, r.r - p->m.pad, r.b }, it->text + f->start, f->len,
                       s.font, s.fg, b->width > 0 ? SLIT__TEXT_ELLIPSIS : 0);   /* '&' is text: no accelerators yet */
        if (st & SLIT__ST_FOCUS) ring(port, r, p->ring, k->c[SLIT__C_RING]);
    }
    if (port->clip) port->clip(port->ctx, 0);
    if (p->has_bar) {
        port->fill(port->ctx, p->sb.track, k->c[SLIT__C_BG2]);
        port->fill(port->ctx, p->sb.thumb, k->c[SLIT__C_LINE]);
        port->fill(port->ctx, p->sb.up, k->c[SLIT__C_BG3]);
        port->fill(port->ctx, p->sb.down, k->c[SLIT__C_BG3]);
        port->text(port->ctx, p->sb.up, slit__glyph(p->unicode, SLIT__G_UP), 1, SLIT__FONT_NORMAL, k->c[SLIT__C_FG], SLIT__TEXT_CENTER);
        port->text(port->ctx, p->sb.down, slit__glyph(p->unicode, SLIT__G_DOWN), 1, SLIT__FONT_NORMAL, k->c[SLIT__C_FG], SLIT__TEXT_CENTER);
    }
    if (p->edit_area.b > p->edit_area.t) {
        int active = p->editing >= 0;
        port->fill(port->ctx, p->edit_area, k->c[active ? SLIT__C_EDIT_BG : SLIT__C_BG2]);
        if (active) ring(port, p->edit_area, p->ring, k->c[SLIT__C_RING]);
        else port->fill(port->ctx, (slit__rect){ p->edit_area.l, p->edit_area.t, p->edit_area.r, p->edit_area.t + 1 },
                        k->c[SLIT__C_LINE]);
        slit__rect t = slit__inset(p->edit_area, p->m.pad);
        t.b = t.t + p->m.line_h - 2 * p->m.pad;
        if (t.b > p->edit_area.b) t.b = p->edit_area.b;
        if (t.b < t.t) t.b = t.t;
        int b = p->editing;
        if (b > 0 && p->box[b - 1].kind == SLIT__BOX && p->box[b - 1].behaviour == SLIT__B_NONE && p->box[b - 1].text)
            port->text(port->ctx, t, p->box[b - 1].text, p->box[b - 1].len, SLIT__FONT_NORMAL, k->c[SLIT__C_FG], 0);
        else if (b < 0 && p->status)
            port->text(port->ctx, t, p->status, p->status_len, SLIT__FONT_NORMAL, k->c[SLIT__C_MUTED], SLIT__TEXT_ELLIPSIS);
    }
}

void slit__panel_reveal(slit__panel *p, int b) {
    int first = -1, last = -1;
    for (int i = 0; i < p->nfrag; i++)
        if (p->frags[i].item == b) { if (first < 0) first = p->frags[i].line; last = p->frags[i].line; }
    if (first < 0) return;
    if (last >= p->top + p->visible) p->top = last - p->visible + 1;
    if (first < p->top) p->top = first;
    bar(p);
}

int slit__panel_edit_open(slit__panel *p, const slit__port *port, int b) {
    if (b < 0 || b >= p->n || p->box[b].behaviour != SLIT__B_EDIT || (p->box[b].flags & SLIT__BF_DISABLED)) return 0;
    if (!port->edit_open || p->edit_lines <= 0) return 0;
    int old_h = p->edit_area.b - p->edit_area.t;
    p->editing = b; p->eid = p->box[b].id; p->eindex = p->box[b].index;
    set_focus(p, b);
    areas(p);
    if ((p->edit_area.b - p->edit_area.t) != old_h) {
        if (reflow(p, port) == 0) slit__panel_reveal(p, b);
    } else bar(p);
    int n = 0;
    while (p->box[b].buf && p->box[b].cap > 0 && n < p->box[b].cap && p->box[b].buf[n]) n++;
    port->edit_open(port->ctx, edit_rect(p, port), p->box[b].buf, n,
                    (p->box[b].flags & SLIT__BF_MULTILINE) ? SLIT__EDIT_MULTILINE : 0);
    return 1;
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

int slit__panel_key(slit__panel *p, const slit__port *port, unsigned vk, unsigned mods, slit__event *e) {
    e->kind = 0;
    int ctrl = mods & SLIT__M_CTRL, f = p->focus;
    if (p->editing >= 0) {                       /* the native box sends only these here */
        int multi = p->box[p->editing].flags & SLIT__BF_MULTILINE;
        if (vk == SLIT__K_ENTER && (ctrl || !multi)) return slit__panel_edit_end(p, port, 1, e);
        if (vk == SLIT__K_ESC) return slit__panel_edit_end(p, port, 0, e);
        if (vk == SLIT__K_TAB && !ctrl) { slit__panel_edit_end(p, port, 1, e); move_focus(p, (mods & SLIT__M_SHIFT) ? -1 : 1); return 1; }
        return 0;
    }
    if (mods & SLIT__M_ALT) return 0;
    const slit__box *x = f >= 0 ? &p->box[f] : 0;
    int range = x && x->behaviour == SLIT__B_RANGE, page = x && x->step > 0 ? x->step : 1;
    switch (vk) {
    case SLIT__K_TAB: return ctrl ? 0 : move_focus(p, (mods & SLIT__M_SHIFT) ? -1 : 1);
    case SLIT__K_UP: return move_focus(p, -1);
    case SLIT__K_DOWN: return move_focus(p, 1);
    case SLIT__K_LEFT: case SLIT__K_RIGHT:
        return x ? step(p, f, vk == SLIT__K_RIGHT ? 1 : -1, (unsigned)page, 0, e) : 0;
    case SLIT__K_HOME: case SLIT__K_END:
        if (ctrl || !range) return scroll(p, vk == SLIT__K_HOME ? 0 : p->lines);
        return step(p, f, 0, 0u, vk == SLIT__K_HOME ? -1 : 1, e);
    case SLIT__K_PGUP: case SLIT__K_PGDN: {
        int d = vk == SLIT__K_PGDN ? 1 : -1;
        if (range && !ctrl) {
            unsigned span = x->max > x->min ? (unsigned)x->max - (unsigned)x->min : 0u;
            unsigned big = span / 10u;
            return step(p, f, d, big > (unsigned)page ? big : (unsigned)page, 0, e);
        }
        return scroll(p, p->top + d * (p->visible > 1 ? p->visible - 1 : 1));
    }
    case SLIT__K_SPACE: return x ? activate(p, port, f, e) : 0;
    case SLIT__K_F2: return x && x->behaviour == SLIT__B_EDIT ? slit__panel_edit_open(p, port, f) : 0;
    case SLIT__K_ENTER:
        if (x && (x->behaviour == SLIT__B_PRESS || x->behaviour == SLIT__B_EDIT)) return activate(p, port, f, e);
        for (int i = 0; i < p->n; i++)
            if ((p->box[i].flags & SLIT__BF_DEFAULT) && slit__box_focusable(&p->box[i])) return activate(p, port, i, e);
        return 0;
    case SLIT__K_ESC:
        for (int i = 0; i < p->n; i++)
            if ((p->box[i].flags & SLIT__BF_CANCEL) && slit__box_focusable(&p->box[i])) return activate(p, port, i, e);
        return 0;
    }
    return 0;
}

int slit__panel_click(slit__panel *p, const slit__port *port, int x, int y, slit__event *e) {
    e->kind = 0;
    if (p->editing >= 0) {                       /* one gesture: a click elsewhere commits, no more */
        if (slit__rect_has(p->edit_area, x, y)) return 0;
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
    if (!slit__rect_has(p->content, x, y)) return 0;
    int fx = x - p->content.l, fy = y - p->content.t + p->top * p->m.line_h;
    int k = slit__flow_hit(p->frags, p->nfrag, fx, fy);
    if (k < 0) return 0;
    int b = p->frags[k].item;
    slit__box *bx = &p->box[b];
    if (!slit__box_focusable(bx)) return 0;
    set_focus(p, b);
    slit__rect r = p->frags[k].r;
    if (bx->behaviour == SLIT__B_PICK && bx->form == SLIT__PICK_CHOICE)   /* the left third steps back */
        return step(p, b, fx < r.l + (r.r - r.l) / 3 ? -1 : 1, 1u, 0, e);
    if (bx->behaviour == SLIT__B_RANGE) {        /* the cell under x: filled through it; '[' is min */
        const slit__item *it = &p->items[b];
        int at = fx - r.l - p->m.pad;
        int cg = max_glyph_w(port, p->unicode, SLIT__G_FULL, SLIT__G_EMPTY, it->font, 0);
        int ow = p->unicode ? 0 : port->measure(port->ctx, L"[", 1, it->font, 0);
        int cell = at < ow ? -1 : (cg > 0 ? (at - ow) / cg : 10);
        if (cell >= 10 || bx->max < bx->min) return 1;   /* on ']' or the number: nothing */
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
        if (v != bx->value) { bx->value = v; *e = (slit__event){ SLIT__B_RANGE, bx->id, bx->index, v, 0 }; }
        return 1;
    }
    return activate(p, port, b, e);
}

int slit__panel_drag(slit__panel *p, int y) {
    if (!p->drag || !p->has_bar) return 0;
    int span = (p->sb.track.b - p->sb.track.t) - (p->sb.thumb.b - p->sb.thumb.t);
    int max_top = p->lines - p->visible;
    int dy = y - p->drag_off - p->sb.track.t;
    int nt = (span <= 0 || max_top <= 0 || dy <= 0) ? 0
           : dy >= span ? max_top : (int)slit__scale_u32((unsigned)dy, (unsigned)max_top, (unsigned)span, 1);
    nt = slit__scroll_clamp(nt, p->lines, p->visible);
    if (nt == p->top) return 0;
    return scroll(p, nt);
}

void slit__panel_drag_end(slit__panel *p) { p->drag = 0; }

int slit__panel_wheel(slit__panel *p, int notches) {
    if (p->editing >= 0 || p->lines <= p->visible) return 0;
    if (notches > 100000) notches = 100000;
    if (notches < -100000) notches = -100000;
    return scroll(p, p->top - 3 * notches);
}
