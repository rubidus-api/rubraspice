/* L2 flow layout (RFC-0002). Platform-free. */
#include "flow.h"

typedef struct {
    const slit__port *p; const slit__flow_metrics *m;
    slit__frag *f; int cap, n;
    int line, x, first;          /* current line, its x, its first frag */
    int fills;                   /* fills on the current line */
} flow;

static int is_high(wchar_t c) { return (unsigned short)c >= 0xD800 && (unsigned short)c <= 0xDBFF; }

static int text_w(flow *s, const slit__item *it, int start, int len) {
    return s->p->measure(s->p->ctx, it->text + start, len, it->font, 0) + 2 * s->m->pad;
}

/* Ends the current line: the fills share what is left, and boxes after them move right. */
static void end_line(flow *s) {
    if (s->fills) {
        int left = s->m->width - s->x;
        if (left < 0) left = 0;
        int share = left / s->fills, extra = left - share * s->fills, shift = 0;
        for (int k = s->first; k < s->n; k++) {
            s->f[k].r.l += shift;
            if (s->f[k].len < 0) {                     /* a fill (marked by len -1 while open) */
                int w = share + (extra-- > 0);
                s->f[k].r.r = s->f[k].r.l + w; shift += w; s->f[k].len = 0;
            } else s->f[k].r.r += shift;
        }
    }
    s->line++; s->x = 0; s->first = s->n; s->fills = 0;
}

static int next_x(const flow *s) {
    if (s->n == s->first) return 0;
    int x = s->x + s->m->gap;
    if (s->m->tab > 0 && !s->fills) x = slit__align_up(x, s->m->tab);
    return x;
}

static int put(flow *s, int item, int start, int len, int w) {
    if (s->n == s->cap) return 0;
    if (len < 0) {
        if (s->n > s->first) s->x += s->m->gap;
    } else {
        s->x = next_x(s);
    }
    int t = s->line * s->m->line_h;
    s->f[s->n++] = (slit__frag){ item, start, len, s->line, { s->x, t, s->x + w, t + s->m->line_h } };
    s->x += w;
    return 1;
}

/* How many units of the text from start fit in avail px of text, ending after a space when one
 * is there; 0 if not even a word fits and the line already holds something. */
static int cut(flow *s, const slit__item *it, int start, int avail, int line_empty) {
    int len = it->len - start;
    int fit = avail > 0 ? s->p->fit(s->p->ctx, it->text + start, len, it->font, avail) : 0;
    if (fit >= len) return len;
    for (int k = fit; k > 0; k--)                      /* the last space inside what fits */
        if (it->text[start + k - 1] == L' ') return k;
    if (!line_empty) return 0;
    if (fit > 0) return fit;
    return (is_high(it->text[start]) && len > 1) ? 2 : 1;   /* nothing fits: one character anyway */
}

int slit__flow_ex(const slit__port *p, const slit__item *it, int n, const slit__flow_metrics *m,
                  int no_wrap, slit__frag *frags, int cap, int *lines) {
    flow s = { p, m, frags, cap, 0, 0, 0, 0, 0 };
    int any = 0;
    for (int i = 0; i < n; i++) {
        const slit__item *a = &it[i];
        if (a->kind == SLIT__BREAK) { end_line(&s); any = 1; continue; }
        if (a->kind == SLIT__FILL) {
            if (!put(&s, i, 0, -1, 0)) return -1;
            s.fills++; any = 1; continue;
        }
        int raw = a->width > 0 ? a->width : text_w(&s, a, 0, a->len);
        int w = raw;
        if (a->width <= 0 && m->cell > 0 && (no_wrap || raw <= m->width)) {
            w = slit__align_up(raw, m->cell);
            if (!no_wrap && w > m->width) w = m->width;
        }
        if (no_wrap) {
            if (!put(&s, i, 0, a->len, w)) return -1;
            any = 1; continue;
        }
        int room = m->width - next_x(&s);
        if (w <= room || (s.n == s.first && a->width > 0)) {         /* fits (a fixed box is never cut) */
            if (!put(&s, i, 0, a->len, w)) return -1;
            any = 1; continue;
        }
        if (w <= m->width || a->width > 0) {                     /* fits a line of its own */
            end_line(&s);
            if (!put(&s, i, 0, a->len, w)) return -1;
            any = 1; continue;
        }
        for (int start = 0; start < a->len;) {                   /* wider than a line: cut it */
            room = m->width - next_x(&s);
            int k = cut(&s, a, start, room - 2 * m->pad, s.n == s.first);
            if (k == 0) { end_line(&s); continue; }
            if (!put(&s, i, start, k, text_w(&s, a, start, k))) return -1;
            start += k; any = 1;
            if (start < a->len) end_line(&s);
        }
    }
    if (s.n > s.first) end_line(&s);
    else if (!any) s.line = 0;
    *lines = s.line;
    return s.n;
}

int slit__flow(const slit__port *p, const slit__item *it, int n, const slit__flow_metrics *m,
               slit__frag *frags, int cap, int *lines) {
    return slit__flow_ex(p, it, n, m, 0, frags, cap, lines);
}

int slit__scroll_clamp(int top, int lines, int visible) {
    if (visible <= 0 || lines <= visible) return 0;
    int max = lines - visible;
    return top < 0 ? 0 : top > max ? max : top;
}

static int sb_axis(int p0, int p1, int arrow, int min_thumb, int total, int vis, int pos,
                   int seg[4][2]) {
    if (total <= vis || vis <= 0) return 0;
    int len = p1 > p0 ? p1 - p0 : 0;
    if (arrow > 0 && len / 2 < arrow) {
        int mid = p0 + len / 2;
        seg[0][0] = seg[0][1] = p0;                 /* track (empty) */
        seg[1][0] = p0; seg[1][1] = mid;            /* up / left arrow */
        seg[2][0] = mid; seg[2][1] = p1;            /* down / right arrow */
    } else {
        seg[2][0] = p1 - arrow; seg[2][1] = p1;
        seg[1][0] = p1 - 2 * arrow; seg[1][1] = p1 - arrow;
        seg[0][0] = p0; seg[0][1] = p1 - 2 * arrow;
    }
    int tlen = seg[0][1] > seg[0][0] ? seg[0][1] - seg[0][0] : 0;
    int sz = (int)slit__scale_u32((unsigned)vis, (unsigned)tlen, (unsigned)total, 0);
    if (sz < min_thumb) sz = min_thumb;
    if (sz > tlen) sz = tlen;
    pos = slit__scroll_clamp(pos, total, vis);
    int off = seg[0][0] + (int)slit__scale_u32((unsigned)pos, (unsigned)(tlen - sz), (unsigned)(total - vis), 0);
    seg[3][0] = off; seg[3][1] = off + sz;          /* thumb */
    return 1;
}

int slit__scrollbar_layout(slit__rect v, int bar_w, int arrow_h, int min_thumb,
                           int lines, int visible, int top, slit__scrollbar *sb) {
    int s[4][2];
    if (!sb_axis(v.t, v.b, arrow_h, min_thumb, lines, visible, top, s)) return 0;
    int l = v.r - bar_w;
    sb->bar   = (slit__rect){ l, v.t,     v.r, v.b };
    sb->track = (slit__rect){ l, s[0][0], v.r, s[0][1] };
    sb->up    = (slit__rect){ l, s[1][0], v.r, s[1][1] };
    sb->down  = (slit__rect){ l, s[2][0], v.r, s[2][1] };
    sb->thumb = (slit__rect){ l, s[3][0], v.r, s[3][1] };
    return 1;
}

int slit__scrollbar_hit(const slit__scrollbar *sb, int x, int y) {
    if (slit__rect_has(sb->up, x, y)) return SLIT__HIT_UP;
    if (slit__rect_has(sb->down, x, y)) return SLIT__HIT_DOWN;
    if (slit__rect_has(sb->thumb, x, y)) return SLIT__HIT_THUMB;
    if (slit__rect_has(sb->track, x, y)) return y < sb->thumb.t ? SLIT__HIT_PAGE_UP : SLIT__HIT_PAGE_DOWN;
    return SLIT__HIT_NONE;
}

int slit__hscrollbar_layout(slit__rect v, int bar_h, int arrow_w, int min_thumb,
                             int content_w, int view_w, int scroll_x, slit__hscrollbar *sb) {
    int s[4][2];
    if (!sb_axis(v.l, v.r, arrow_w, min_thumb, content_w, view_w, scroll_x, s)) return 0;
    int t = v.b - bar_h;
    sb->bar   = (slit__rect){ v.l,     t, v.r,     v.b };
    sb->track = (slit__rect){ s[0][0], t, s[0][1], v.b };
    sb->left  = (slit__rect){ s[1][0], t, s[1][1], v.b };
    sb->right = (slit__rect){ s[2][0], t, s[2][1], v.b };
    sb->thumb = (slit__rect){ s[3][0], t, s[3][1], v.b };
    return 1;
}

int slit__hscrollbar_hit(const slit__hscrollbar *sb, int x, int y) {
    if (slit__rect_has(sb->left, x, y)) return SLIT__HIT_UP;
    if (slit__rect_has(sb->right, x, y)) return SLIT__HIT_DOWN;
    if (slit__rect_has(sb->thumb, x, y)) return SLIT__HIT_THUMB;
    if (slit__rect_has(sb->track, x, y)) return x < sb->thumb.l ? SLIT__HIT_PAGE_UP : SLIT__HIT_PAGE_DOWN;
    return SLIT__HIT_NONE;
}

int slit__flow_hit(const slit__frag *f, int n, int x, int y) {
    for (int k = 0; k < n; k++) if (slit__rect_has(f[k].r, x, y)) return k;
    return -1;
}
