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

int slit__scrollbar_layout(slit__rect v, int bar_w, int arrow_h, int min_thumb,
                           int lines, int visible, int top, slit__scrollbar *sb) {
    if (lines <= visible || visible <= 0) return 0;
    int bar_h = v.b - v.t;
    if (bar_h < 0) bar_h = 0;
    sb->bar = (slit__rect){ v.r - bar_w, v.t, v.r, v.b };
    if (arrow_h > 0 && bar_h / 2 < arrow_h) {
        int mid = v.t + bar_h / 2;
        sb->track = (slit__rect){ v.r - bar_w, v.t, v.r, v.t };
        sb->up = (slit__rect){ v.r - bar_w, v.t, v.r, mid };
        sb->down = (slit__rect){ v.r - bar_w, mid, v.r, v.b };
    } else {
        sb->down = (slit__rect){ v.r - bar_w, v.b - arrow_h, v.r, v.b };
        sb->up = (slit__rect){ v.r - bar_w, v.b - 2 * arrow_h, v.r, v.b - arrow_h };
        sb->track = (slit__rect){ v.r - bar_w, v.t, v.r, v.b - 2 * arrow_h };
    }
    int th = sb->track.b - sb->track.t;
    if (th < 0) th = 0;
    int h = (int)slit__scale_u32((unsigned)visible, (unsigned)th, (unsigned)lines, 0);
    if (h < min_thumb) h = min_thumb;
    if (h > th) h = th;
    top = slit__scroll_clamp(top, lines, visible);
    unsigned max_top = (unsigned)(lines - visible);
    int y = sb->track.t + (int)slit__scale_u32((unsigned)top, (unsigned)(th - h), max_top, 0);
    sb->thumb = (slit__rect){ sb->track.l, y, sb->track.r, y + h };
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
    if (content_w <= view_w || view_w <= 0) return 0;
    int bar_len = v.r - v.l;
    if (bar_len < 0) bar_len = 0;
    sb->bar = (slit__rect){ v.l, v.b - bar_h, v.r, v.b };
    if (arrow_w > 0 && bar_len / 2 < arrow_w) {
        int mid = v.l + bar_len / 2;
        sb->track = (slit__rect){ v.l, v.b - bar_h, v.l, v.b };
        sb->left = (slit__rect){ v.l, v.b - bar_h, mid, v.b };
        sb->right = (slit__rect){ mid, v.b - bar_h, v.r, v.b };
    } else {
        sb->right = (slit__rect){ v.r - arrow_w, v.b - bar_h, v.r, v.b };
        sb->left = (slit__rect){ v.r - 2 * arrow_w, v.b - bar_h, v.r - arrow_w, v.b };
        sb->track = (slit__rect){ v.l, v.b - bar_h, v.r - 2 * arrow_w, v.b };
    }
    int tw = sb->track.r - sb->track.l;
    if (tw < 0) tw = 0;
    int w = (int)slit__scale_u32((unsigned)view_w, (unsigned)tw, (unsigned)content_w, 0);
    if (w < min_thumb) w = min_thumb;
    if (w > tw) w = tw;
    scroll_x = slit__scroll_clamp(scroll_x, content_w, view_w);
    unsigned max_x = (unsigned)(content_w - view_w);
    int x = sb->track.l + (int)slit__scale_u32((unsigned)scroll_x, (unsigned)(tw - w), max_x, 0);
    sb->thumb = (slit__rect){ x, sb->track.t, x + w, sb->track.b };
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
