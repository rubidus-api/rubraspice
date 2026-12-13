/* L1 for GDI and the L3 window behind the public header (RFC-0001 D6a, D8, D10, D11, H6-H8;
 * RFC-0002). One window class; the panel inside; the edit area as a native EDIT. No C runtime. */
#include "../slit_gui.h"
#include "win_core.h"
typedef slit_gui_win slit__win;

struct slit_gui_win {
    HWND hwnd, edit; WNDPROC edit_old; unsigned edit_flags;
    slit_gui_desc d;
    DWORD thread, ime_ext_at; int full;
    slit__port port; slit__panel panel; slit__look look;
    HDC mdc; HBITMAP back, back_old; int back_w, back_h;
    HFONT font[SLIT__FONT_COUNT];
    int dpi, ime_note, ime_ext, in_key, committing, describing, closing, owned_hwnd;
    slit__life life; int wheel_acc;
    int max_boxes, text_cap, text_used;
    wchar_t *text, status[128];
};

static const struct { DWORD style, ex; } kinds[4] = {
    [SLIT_GUI_PANEL]   = { WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 0 },
    [SLIT_GUI_POPUP]   = { WS_POPUP | WS_CLIPCHILDREN, WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW },
    [SLIT_GUI_OVERLAY] = { WS_POPUP, WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT },
    [SLIT_GUI_CHILD]   = { WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP, 0 },
};
static int is_interactive_host(slit_gui_kind k) { return k == SLIT_GUI_PANEL || k == SLIT_GUI_CHILD; }

static unsigned cref(unsigned rgb) { return (rgb >> 16 & 0xFF) | (rgb & 0xFF00) | (rgb & 0xFF) << 16; }
static unsigned rgbof(COLORREF c) { return cref((unsigned)c); }   /* the same swap both ways */

/* ---- L1 over GDI; ctx is the window ---- */
static HFONT select_font(slit__win *w, int font) {
    if (font < 0 || font >= SLIT__FONT_COUNT) font = SLIT__FONT_NORMAL;
    return w->font[font];
}
static void g_fill(void *ctx, slit__rect r, unsigned rgb) {
    slit__win *w = ctx; RECT q = { r.l, r.t, r.r, r.b };
    SetDCBrushColor(w->mdc, cref(rgb)); FillRect(w->mdc, &q, GetStockObject(DC_BRUSH));
}
static void g_text(void *ctx, slit__rect r, const wchar_t *s, int n, int font, unsigned rgb, unsigned flags) {
    slit__win *w = ctx; RECT q = { r.l, r.t, r.r, r.b };
    HFONT hf = select_font(w, font); if (hf) SelectObject(w->mdc, hf);
    SetTextColor(w->mdc, cref(rgb)); SetBkMode(w->mdc, TRANSPARENT);
    UINT f = DT_SINGLELINE | DT_VCENTER | DT_NOCLIP;
    f |= (flags & SLIT__TEXT_HIDEPREFIX) ? DT_HIDEPREFIX : (flags & SLIT__TEXT_SHOWPREFIX) ? 0 : DT_NOPREFIX;
    if (flags & SLIT__TEXT_ELLIPSIS) f = (f & ~DT_NOCLIP) | DT_END_ELLIPSIS;
    if (flags & SLIT__TEXT_CENTER) f |= DT_CENTER;
    DrawTextW(w->mdc, s, n, &q, f);
}
static void g_clip(void *ctx, const slit__rect *r) {
    slit__win *w = ctx;
    if (r) IntersectClipRect(w->mdc, r->l, r->t, r->r, r->b); else SelectClipRgn(w->mdc, NULL);
}
static int g_measure(void *ctx, const wchar_t *s, int n, int font, int *lh) {
    slit__win *w = ctx; SIZE z = { 0, 0 };
    HFONT hf = select_font(w, font); if (hf) SelectObject(w->mdc, hf);
    if (n > 0) GetTextExtentPoint32W(w->mdc, s, n, &z);
    if (lh) { TEXTMETRICW tm; GetTextMetricsW(w->mdc, &tm); *lh = tm.tmHeight; }
    return z.cx;
}
static int g_fit(void *ctx, const wchar_t *s, int n, int font, int max_px) {
    slit__win *w = ctx; int fit = 0; SIZE z;
    HFONT hf = select_font(w, font); if (hf) SelectObject(w->mdc, hf);
    if (n <= 0 || max_px <= 0 || !GetTextExtentExPointW(w->mdc, s, n, max_px, &fit, NULL, &z)) return 0;
    if (fit > 0 && fit < n && (unsigned short)s[fit - 1] >= 0xD800 && (unsigned short)s[fit - 1] <= 0xDBFF) fit--;   /* U1 */
    return fit;
}
static unsigned g_clock(void *ctx) { (void)ctx; return GetTickCount(); }
static void g_timer(void *ctx, int id, unsigned ms) {
    slit__win *w = ctx;
    if (ms) SetTimer(w->hwnd, (UINT_PTR)id, ms, NULL); else KillTimer(w->hwnd, (UINT_PTR)id);
}

static void back_buffer(slit__win *w, int cw, int ch);
static void win_release(slit__win *w) {
    if (!w || !slit__life_release(&w->life)) return;
    back_buffer(w, 0, 0);
    if (w->mdc) {
        SelectObject(w->mdc, GetStockObject(SYSTEM_FONT));
        for (int k = 0; k < SLIT__FONT_COUNT; k++)
            if (w->font[k]) { DeleteObject(w->font[k]); w->font[k] = NULL; }
        DeleteDC(w->mdc);
        w->mdc = NULL;
    } else {
        for (int k = 0; k < SLIT__FONT_COUNT; k++)
            if (w->font[k]) { DeleteObject(w->font[k]); w->font[k] = NULL; }
    }
    HeapFree(GetProcessHeap(), 0, w);
}

static LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM wp, LPARAM lp);
static void g_edit_open(void *ctx, slit__rect r, const wchar_t *s, int n, unsigned flags) {
    slit__win *w = ctx;
    if (!w || !slit__life_alive(&w->life) || !w->hwnd) return;
    if (w->edit && s && flags != w->edit_flags) { DestroyWindow(w->edit); w->edit = NULL; }
    if (!w->edit) {
        DWORD st = WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL;
        if (flags & SLIT__EDIT_MULTILINE) st |= ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL;
        w->edit = CreateWindowExW(0, L"EDIT", L"", st, r.l, r.t, r.r - r.l, r.b - r.t, w->hwnd, NULL,
                                  (HINSTANCE)GetWindowLongPtrW(w->hwnd, GWLP_HINSTANCE), NULL);
        if (!w->edit) return;
        w->edit_flags = flags;
        SendMessageW(w->edit, WM_SETFONT, (WPARAM)w->font[SLIT__FONT_NORMAL], 0);
        w->edit_old = (WNDPROC)GetWindowLongPtrW(w->edit, GWLP_WNDPROC);
        SetWindowLongPtrW(w->edit, GWLP_USERDATA, (LONG_PTR)w);
        SetWindowLongPtrW(w->edit, GWLP_WNDPROC, (LONG_PTR)edit_proc);
    } else MoveWindow(w->edit, r.l, r.t, r.r - r.l, r.b - r.t, TRUE);
    if (s && n >= 0 && (SIZE_T)n < (~(SIZE_T)0) / sizeof(wchar_t) - 1) {
        wchar_t stack_buf[512], *z = stack_buf;
        if (n >= (int)(sizeof stack_buf / sizeof *stack_buf))
            z = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)n + 1) * sizeof *z);
        if (z) {
            for (int k = 0; k < n; k++) z[k] = s[k];
            z[n] = 0; SetWindowTextW(w->edit, z);
            if (z != stack_buf) HeapFree(GetProcessHeap(), 0, z);
        }
        SendMessageW(w->edit, EM_SETSEL, (WPARAM)n, (LPARAM)n);
        w->ime_note = 0; w->ime_ext = 0;
        SetFocus(w->edit);
    }
}
static int g_edit_text(void *ctx, wchar_t *buf, int cap) {
    slit__win *w = ctx;
    if (cap <= 0 || !buf) return 0;
    buf[0] = 0;
    if (!w || w->life.destroyed) return 0;
    HWND e = w->edit;
    if (!e) return 0;
    w->committing = 1;
    if (GetFocus() == e && !w->life.destroyed && w->hwnd) SetFocus(w->hwnd);
    MSG m;
    for (int k = 0; k < 64 && !w->life.destroyed && IsWindow(e) && PeekMessageW(&m, e, 0, 0, PM_REMOVE); k++) {
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    w->committing = 0;
    return (!w->life.destroyed && IsWindow(e)) ? GetWindowTextW(e, buf, cap) : 0;
}
static void g_edit_close(void *ctx) {
    slit__win *w = ctx;
    if (!w || !w->edit) return;
    HWND e = w->edit; w->edit = NULL;
    if (!w->life.destroyed && w->hwnd && GetFocus() == e) SetFocus(w->hwnd);
    DestroyWindow(e);
}

/* ---- look, fonts, metrics ---- */
static void read_look(slit__win *w) {
    HIGHCONTRASTW hc = { sizeof hc, 0, 0 };
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        unsigned *c = w->look.c;                 /* D10: the system's colours */
        c[SLIT__C_BG] = c[SLIT__C_BG2] = c[SLIT__C_BG3] = c[SLIT__C_EDIT_BG] = rgbof(GetSysColor(COLOR_WINDOW));
        c[SLIT__C_FG] = c[SLIT__C_MUTED] = c[SLIT__C_LINE] = c[SLIT__C_DANGER] = rgbof(GetSysColor(COLOR_WINDOWTEXT));
        c[SLIT__C_ACCENT] = c[SLIT__C_SELECT] = c[SLIT__C_RING] = rgbof(GetSysColor(COLOR_HIGHLIGHT));
        c[SLIT__C_ON_ACCENT] = rgbof(GetSysColor(COLOR_HIGHLIGHTTEXT));
        return;
    }
    DWORD v = 1, sz = sizeof v;                  /* a missing value means light */
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &sz);
    w->look = v ? slit__look_light : slit__look_dark;
}
static void *resolve_proc(void *volatile *slot, const wchar_t *dll, const char *name, int load) {
    void *p = InterlockedCompareExchangePointer(slot, NULL, NULL);
    if (!p) {
        HMODULE m = load ? LoadLibraryW(dll) : GetModuleHandleW(dll);
        void *resolved = m ? (void *)GetProcAddress(m, name) : NULL;
        void *cand = resolved ? resolved : (void *)(UINT_PTR)1;
        void *prev = InterlockedCompareExchangePointer(slot, cand, NULL);
        if (prev) {
            if (load && m) FreeLibrary(m);
            p = prev;
        } else {
            p = cand;
        }
    }
    return p == (void *)(UINT_PTR)1 ? NULL : p;
}
static int dpi_of(HWND h) {
    typedef UINT (WINAPI *fn_t)(HWND);
    static void *volatile slot;
    fn_t fn = (fn_t)resolve_proc(&slot, L"user32.dll", "GetDpiForWindow", 0);
    if (fn && h) return (int)fn(h);
    HDC dc = GetDC(NULL); int d = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc) ReleaseDC(NULL, dc);
    return d > 0 ? d : 96;
}
static int dpi_of_monitor(HMONITOR mon) {
    typedef HRESULT (WINAPI *fn_t)(HMONITOR, int, UINT *, UINT *);
    static void *volatile slot;
    fn_t fn = (fn_t)resolve_proc(&slot, L"shcore.dll", "GetDpiForMonitor", 1);
    if (fn && mon) {
        UINT dx = 0, dy = 0;
        if (fn(mon, 0, &dx, &dy) == 0 && dy > 0) return (int)dy;
    }
    return 0;
}
static int is_touch(const slit__win *w) {
    if (w->d.flags & SLIT_GUI_TOUCH) return 1;
    if (w->d.flags & SLIT_GUI_COMPACT) return 0;
    return is_interactive_host(w->d.kind);
}
static void make_fonts(slit__win *w) {
    NONCLIENTMETRICSW nm = { .cbSize = sizeof nm };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
    LOGFONTW lf = nm.lfMessageFont;
    lf.lfHeight = -slit__px(w->d.font_dip, w->dpi); lf.lfWidth = 0;
    HFONT old[SLIT__FONT_COUNT];
    for (int k = 0; k < SLIT__FONT_COUNT; k++) { old[k] = w->font[k]; w->font[k] = NULL; }
    if (w->mdc) SelectObject(w->mdc, GetStockObject(SYSTEM_FONT));
    lf.lfWeight = FW_NORMAL; w->font[SLIT__FONT_NORMAL] = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_BOLD; w->font[SLIT__FONT_BOLD] = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_NORMAL; lf.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    static const wchar_t mono[] = L"Consolas";
    for (int k = 0; k < (int)(sizeof mono / sizeof *mono); k++) lf.lfFaceName[k] = mono[k];
    w->font[SLIT__FONT_KEY] = CreateFontIndirectW(&lf);
    if (w->edit) SendMessageW(w->edit, WM_SETFONT, (WPARAM)w->font[SLIT__FONT_NORMAL], TRUE);
    for (int k = 0; k < SLIT__FONT_COUNT; k++) if (old[k]) DeleteObject(old[k]);
    int th = 0; g_measure(w, L"", 0, SLIT__FONT_NORMAL, &th);
    int cw = g_measure(w, L"W", 1, SLIT__FONT_NORMAL, 0);
    int ch = g_measure(w, L"\xD55C", 1, SLIT__FONT_NORMAL, 0);
    int c0 = g_measure(w, L"0", 1, SLIT__FONT_NORMAL, 0);
    int cell = cw > ch ? cw : ch;
    if (c0 > cell) cell = c0;
    if (cell <= 0) cell = slit__px(w->d.font_dip, w->dpi);
    slit__panel_metrics(&w->panel, th, cell, w->dpi, is_touch(w));
}

/* ---- describe, layout, events ---- */
static slit_gui_status check_win(const slit__win *w) {
    if (!w) return SLIT_GUI_E_ARG;
    if (GetCurrentThreadId() != w->thread) return SLIT_GUI_E_THREAD;
    if (!slit__life_alive(&w->life) || !w->hwnd) return SLIT_GUI_E_STATE;
    return SLIT_GUI_OK;
}
static slit_gui_status put(slit__win *w, const slit__box *b) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if (!w->describing) return SLIT_GUI_E_STATE;
    slit__panel *p = &w->panel;
    if (w->full || p->n >= w->max_boxes || w->text_used > w->text_cap || b->len > w->text_cap - w->text_used) {
        w->full = 1; return SLIT_GUI_E_FULL;
    }   /* D3 */
    slit__box *x = &p->box[p->n];
    *x = *b;
    if (b->text && b->len > 0) {
        x->text = w->text + w->text_used;
        for (int k = 0; k < b->len; k++) w->text[w->text_used++] = b->text[k];
    }
    p->n++;
    return SLIT_GUI_OK;
}
slit_gui_status slit_gui_put(slit__win *w, const slit_gui_box *g) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if (!w->describing) return SLIT_GUI_E_STATE;
    if (!g) return SLIT_GUI_E_ARG;
    if (slit__box_validate(g->behaviour, g->form, g->style, g->flags, g->min, g->max,
                           g->choices != NULL, g->buf != NULL, g->cap, g->width) < 0)
        return SLIT_GUI_E_ARG;
    slit__box b = { .id = g->id, .index = g->index, .text = g->text, .len = g->len, .kind = SLIT__BOX,
                    .behaviour = (unsigned char)g->behaviour, .form = (unsigned char)g->form, .style = (unsigned char)g->style,
                    .flags = g->flags, .rgb = rgbof(g->swatch), .value = g->value, .min = g->min, .max = g->max,
                    .step = g->step, .group = g->group, .choices = g->choices, .buf = g->buf, .cap = g->cap };
    if (b.text && b.len < 0) {
        int lim = w->text_cap - w->text_used + 1;
        b.len = 0;
        while (b.len < lim && b.text[b.len]) b.len++;
    }
    if (!b.text) b.len = 0;
    if (g->width > 0) b.width = slit__px(g->width, w->dpi);   /* again on a DPI change */
    return put(w, &b);
}
slit_gui_status slit_gui_break(slit__win *w) { slit__box b = { .kind = SLIT__BREAK }; return put(w, &b); }
slit_gui_status slit_gui_fill(slit__win *w) { slit__box b = { .kind = SLIT__FILL }; return put(w, &b); }
static int deliver(slit__win *w, const slit__event *e) {
    slit_gui_event g = { e->id, e->index, e->kind, e->value, e->text };
    return w->d.on_event && w->d.on_event(w, &g, w->d.user);
}
static void layout(slit__win *w) {
    if (!slit__life_alive(&w->life) || !w->hwnd) return;
    RECT c; GetClientRect(w->hwnd, &c);
    slit__panel_layout(&w->panel, &w->port, (slit__rect){ 0, 0, c.right, c.bottom });
}
static void describe_only(slit__win *w, slit__event *e) {
    slit__panel *p = &w->panel;
    slit__box was = { 0 }; int open = p->editing >= 0 && p->editing < p->n;
    if (open) was = p->box[p->editing];
    p->n = 0; w->text_used = 0; w->full = 0; w->describing = 1;
    w->d.describe(w, w->d.user);
    w->describing = 0;
    *e = (slit__event){ 0, 0, 0, 0, 0 };
    if (w->life.destroyed) return;
    if (open) {                                  /* D6: its box gone, the edit commits first */
        int found = 0;
        for (int i = 0; i < p->n; i++)
            if (p->box[i].behaviour == SLIT__B_EDIT && p->box[i].id == was.id && p->box[i].index == was.index) found = 1;
        if (!found && was.buf && was.cap > 0) {
            g_edit_text(w, was.buf, was.cap);
            *e = (slit__event){ SLIT__B_EDIT, was.id, was.index, 0, was.buf };
        }
    }
}
static void rebuild(slit__win *w) {
    for (int depth = 0; depth < 8 && slit__life_alive(&w->life); depth++) {
        slit__event e;
        describe_only(w, &e);
        if (!slit__life_alive(&w->life)) return;
        layout(w);                               /* closes the area if its box is gone */
        if (!slit__life_alive(&w->life)) return;
        InvalidateRect(w->hwnd, NULL, FALSE);
        if (!e.kind || !deliver(w, &e) || !slit__life_alive(&w->life)) break;
    }
}
slit_gui_status slit_gui_invalidate(slit__win *w) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if (w->describing) return SLIT_GUI_E_STATE;
    slit__life_retain(&w->life);
    rebuild(w);
    win_release(w);
    return SLIT_GUI_OK;
}
slit_gui_status slit_gui_set_status(slit__win *w, const wchar_t *s) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    int n = 0;
    while (s && s[n] && n < 127) { w->status[n] = s[n]; n++; }
    w->status[n] = 0;
    w->panel.status = w->status; w->panel.status_len = n;
    InvalidateRect(w->hwnd, NULL, FALSE);
    return SLIT_GUI_OK;
}
slit_gui_status slit_gui_close(slit__win *w) {   /* after the current message: never frees w under a caller */
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    return PostMessageW(w->hwnd, WM_CLOSE, 0, 0) ? SLIT_GUI_OK : SLIT_GUI_E_SYSTEM;
}
HWND slit_gui_hwnd(const slit__win *w) { return (w && slit__life_alive(&w->life)) ? w->hwnd : NULL; }
int slit_gui_px(const slit__win *w, int dip) { return slit__px(dip, w ? w->dpi : 96); }

static unsigned mods(void) {
    return (GetKeyState(VK_SHIFT) < 0 ? SLIT__M_SHIFT : 0) | (GetKeyState(VK_CONTROL) < 0 ? SLIT__M_CTRL : 0) |
           (GetKeyState(VK_MENU) < 0 ? SLIT__M_ALT : 0);
}
static void after(slit__win *w, int consumed, const slit__event *e) {
    if (!slit__life_alive(&w->life)) return;
    if (e->kind && deliver(w, e)) { if (slit__life_alive(&w->life)) rebuild(w); }
    else if (consumed && slit__life_alive(&w->life) && w->hwnd) InvalidateRect(w->hwnd, NULL, FALSE);
}

/* The native box's keys (D6, D6a): Enter, Esc and Tab go to the router; an Esc that ends a
 * composition (WM_IME_ENDCOMPOSITION, or an external commit such as Jamotong's EM_REPLACESEL /
 * EN_CHANGE) only ends it. */
static LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    slit__win *w = (slit__win *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!w) return DefWindowProcW(h, m, wp, lp);
    WNDPROC old = w->edit_old;
    if (m == WM_NCDESTROY) {
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)old);
        return CallWindowProcW(old, h, m, wp, lp);
    }
    slit__life_retain(&w->life);
    LRESULT res = 0;
    int multi = w->edit_flags & SLIT__EDIT_MULTILINE;
    switch (m) {
    case WM_IME_ENDCOMPOSITION: w->ime_note = 1; break;
    case EM_REPLACESEL:
        if (lp && ((const wchar_t *)lp)[0] && !w->in_key) { w->ime_ext = 1; w->ime_ext_at = GetTickCount(); }
        break;
    case WM_KEYUP: w->ime_note = 0; break;
    case WM_KEYDOWN:
        if (w->committing) goto done;
        if (wp == VK_PROCESSKEY) break;
        {
            int ended = w->ime_note || (w->ime_ext && (GetTickCount() - w->ime_ext_at) < 250u);
            w->ime_note = 0; w->ime_ext = 0;
            if (wp == VK_ESCAPE && ended) goto done;
        }
        if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB) {
            slit__event e;
            if (slit__panel_key(&w->panel, &w->port, (unsigned)wp, mods(), &e)) { after(w, 1, &e); goto done; }
        }
        w->in_key++;
        res = CallWindowProcW(old, h, m, wp, lp);
        w->in_key--;
        goto done;
    case WM_CHAR:                                /* no beep, no stray character */
        if (wp == 0x1B || wp == L'\t' || wp == 0x0A || (wp == L'\r' && !multi)) goto done;
        w->in_key++;
        res = CallWindowProcW(old, h, m, wp, lp);
        w->in_key--;
        goto done;
    case WM_PASTE: case WM_CUT: case WM_CLEAR: case WM_UNDO:
        w->in_key++;
        res = CallWindowProcW(old, h, m, wp, lp);
        w->in_key--;
        goto done;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
        res = CallWindowProcW(old, h, m, wp, lp);
        w->ime_note = 0; w->ime_ext = 0;
        goto done;
    }
    res = CallWindowProcW(old, h, m, wp, lp);
done:
    win_release(w);
    return res;
}

static void back_buffer(slit__win *w, int cw, int ch) {
    if (w->back && w->back_w == cw && w->back_h == ch) return;
    if (w->back) {
        if (w->mdc && w->back_old) SelectObject(w->mdc, w->back_old);
        DeleteObject(w->back); w->back = NULL; w->back_old = NULL; w->back_w = w->back_h = 0;
    }
    if (cw <= 0 || ch <= 0 || w->life.destroyed || !w->hwnd || !w->mdc) return;
    HDC dc = GetDC(w->hwnd);
    if (!dc) return;
    w->back = CreateCompatibleBitmap(dc, cw, ch);
    ReleaseDC(w->hwnd, dc);
    if (w->back) { w->back_old = SelectObject(w->mdc, w->back); w->back_w = cw; w->back_h = ch; }
}

bool slit_gui_handle_msg(slit__win *w, HWND h, UINT m, WPARAM wp, LPARAM lp, LRESULT *out) {
    if (!w || !h || w->hwnd != h || GetCurrentThreadId() != w->thread || !slit__life_alive(&w->life)) return false;
    slit__life_retain(&w->life);
    LRESULT res = 0;
    bool handled = false;
    slit__event e = { 0, 0, 0, 0, 0 };
    switch (m) {
    case WM_ERASEBKGND: res = 1; handled = true; break;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        if (w->back) {
            slit__panel_paint(&w->panel, &w->port);
            BitBlt(dc, 0, 0, w->back_w, w->back_h, w->mdc, 0, 0, SRCCOPY);
        }
        EndPaint(h, &ps);
        handled = true;
        break;
    }
    case WM_SIZE: {
        int cw = (int)LOWORD(lp), ch = (int)HIWORD(lp);
        back_buffer(w, cw, ch);
        if (cw > 0 && ch > 0) { layout(w); InvalidateRect(h, NULL, FALSE); }
        handled = w->owned_hwnd != 0;
        break;
    }
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        w->dpi = HIWORD(wp); make_fonts(w);
        if (w->owned_hwnd || !(GetWindowLongW(h, GWL_STYLE) & WS_CHILD))
            SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (slit__life_alive(&w->life)) rebuild(w);   /* fixed widths convert again */
        handled = w->owned_hwnd != 0;
        break;
    }
    case WM_SETTINGCHANGE: case WM_THEMECHANGED: case WM_SYSCOLORCHANGE:   /* D10: never per paint */
        read_look(w); InvalidateRect(h, NULL, FALSE);
        if (w->edit) InvalidateRect(w->edit, NULL, TRUE);
        break;
    case WM_SHOWWINDOW: if (wp) read_look(w); break;
    case WM_MOUSEACTIVATE:
        if (!is_interactive_host(w->d.kind)) { res = MA_NOACTIVATE; handled = true; }
        break;
    case WM_GETDLGCODE:
        if (w->d.kind == SLIT_GUI_CHILD || (GetWindowLongW(h, GWL_STYLE) & WS_CHILD)) {
            res = DLGC_WANTARROWS | DLGC_WANTTAB;
            handled = true;
        }
        break;
    case WM_NCHITTEST:
        if (w->d.kind == SLIT_GUI_OVERLAY) { res = HTTRANSPARENT; handled = true; }
        break;
    case WM_SETFOCUS:
        if (w->edit && !w->committing) { SetFocus(w->edit); handled = true; }
        else handled = w->owned_hwnd != 0;
        break;
    case WM_COMMAND:
        if ((HWND)lp == w->edit && HIWORD(wp) == EN_CHANGE && !w->in_key) {
            w->ime_ext = 1; w->ime_ext_at = GetTickCount();
        }
        break;
    case WM_CTLCOLOREDIT:
        if ((HWND)lp == w->edit) {
            HDC dc = (HDC)wp;
            SetTextColor(dc, cref(w->look.c[SLIT__C_FG])); SetBkColor(dc, cref(w->look.c[SLIT__C_EDIT_BG]));
            SetDCBrushColor(dc, cref(w->look.c[SLIT__C_EDIT_BG]));
            res = (LRESULT)GetStockObject(DC_BRUSH);
            handled = true;
        }
        break;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        if (wp == VK_PROCESSKEY) break;
        int c = slit__panel_key(&w->panel, &w->port, (unsigned)wp, mods(), &e);
        if (c) { after(w, 1, &e); handled = true; break; }
        if (w->owned_hwnd && w->d.kind != SLIT_GUI_CHILD && wp == VK_ESCAPE) {
            PostMessageW(h, WM_CLOSE, 0, 0); handled = true;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        if (is_interactive_host(w->d.kind) && !w->edit && GetFocus() != h) SetFocus(h);
        int c = slit__panel_click(&w->panel, &w->port, (short)LOWORD(lp), (short)HIWORD(lp), &e);
        if (w->panel.drag) SetCapture(h);
        after(w, c, &e);
        handled = true;
        break;
    }
    case WM_MOUSEMOVE:
        if (w->panel.drag) {
            if (slit__panel_drag(&w->panel, (short)HIWORD(lp))) InvalidateRect(h, NULL, FALSE);
            handled = true;
        } else handled = w->owned_hwnd != 0;
        break;
    case WM_LBUTTONUP:
        if (w->panel.drag) { slit__panel_drag_end(&w->panel); ReleaseCapture(); handled = true; }
        else handled = w->owned_hwnd != 0;
        break;
    case WM_CAPTURECHANGED:
        if (w->panel.drag || w->owned_hwnd) { slit__panel_drag_end(&w->panel); handled = w->owned_hwnd != 0; }
        break;
    case WM_MOUSEWHEEL: {
        int notches = slit__wheel_step(&w->wheel_acc, (short)HIWORD(wp), WHEEL_DELTA);
        if (notches && slit__panel_wheel(&w->panel, notches)) { InvalidateRect(h, NULL, FALSE); handled = true; }
        else handled = w->owned_hwnd != 0;
        break;
    }
    case WM_CLOSE:
        if (w->owned_hwnd) {
            if (w->d.on_close && !w->closing) { w->closing = 1; w->d.on_close(w, w->d.user); }
            if (!w->life.destroyed) DestroyWindow(h);
            handled = true;
        }
        break;
    case WM_DESTROY:
        g_edit_close(w);
        if (w->d.on_close && !w->closing) { w->closing = 1; w->d.on_close(w, w->d.user); }
        if (w->d.flags & SLIT_GUI_QUIT_ON_CLOSE) PostQuitMessage(0);
        handled = w->owned_hwnd != 0;
        break;
    case WM_NCDESTROY:
        if (w->owned_hwnd) SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        w->hwnd = NULL;
        slit__life_detach(&w->life);             /* drop attached ref; win_release drops this message's ref */
        break;
    }
    if (handled && out) *out = res;
    win_release(w);
    return handled;
}

static LRESULT CALLBACK win_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    slit__win *w = (slit__win *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_NCCREATE) {
        w = ((CREATESTRUCTW *)lp)->lpCreateParams;
        if (!w) return FALSE;
        w->hwnd = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)w);
        slit__life_attach(&w->life);
        return TRUE;
    }
    LRESULT res = 0;
    if (w && slit_gui_handle_msg(w, h, m, wp, lp, &res)) return res;
    return DefWindowProcW(h, m, wp, lp);
}

slit_gui_status slit_gui_edit_open(slit__win *w, int id, int index) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    slit_gui_status out_st = SLIT_GUI_E_ARG;
    slit__life_retain(&w->life);
    for (int i = 0; i < w->panel.n; i++)
        if (w->panel.box[i].behaviour == SLIT__B_EDIT && w->panel.box[i].id == id && w->panel.box[i].index == index) {
            if (!slit__panel_edit_open(&w->panel, &w->port, i)) out_st = SLIT_GUI_E_STATE;
            else {
                if (slit__life_alive(&w->life) && w->hwnd) InvalidateRect(w->hwnd, NULL, FALSE);
                out_st = SLIT_GUI_OK;
            }
            break;
        }
    win_release(w);
    return out_st;
}

static void no_ime(HWND h) {
    typedef BOOL (WINAPI *fn_t)(HWND, void *, DWORD);
    static void *volatile slot;
    fn_t fn = (fn_t)resolve_proc(&slot, L"imm32.dll", "ImmAssociateContextEx", 1);
    if (fn) fn(h, NULL, 0);
}

slit_gui_status slit_gui_show_at(slit__win *w, RECT anchor) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if (w->describing || w->d.kind == SLIT_GUI_CHILD) return SLIT_GUI_E_STATE;
    slit__life_retain(&w->life);
    HWND z = w->d.kind == SLIT_GUI_PANEL ? NULL : HWND_TOPMOST;
    UINT zf = w->d.kind == SLIT_GUI_PANEL ? SWP_NOZORDER : 0;
    RECT work = { 0, 0, 0, 0 };
    HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { .cbSize = sizeof mi };
    if (mon && GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int dpi = dpi_of_monitor(mon);
    if (dpi <= 0) {
        if (!IsWindowVisible(w->hwnd))
            SetWindowPos(w->hwnd, z, anchor.left, anchor.bottom, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | zf);
        dpi = slit__life_alive(&w->life) ? dpi_of(w->hwnd) : 0;
    }
    if (!slit__life_alive(&w->life)) { win_release(w); return SLIT_GUI_E_STATE; }
    if (dpi > 0 && dpi != w->dpi) { w->dpi = dpi; make_fonts(w); }
    read_look(w);
    for (int depth = 0; depth < 8 && slit__life_alive(&w->life); depth++) {
        slit__event e;
        describe_only(w, &e);
        if (!e.kind || !slit__life_alive(&w->life) || !deliver(w, &e)) break;
    }
    if (!slit__life_alive(&w->life)) { win_release(w); return SLIT_GUI_E_STATE; }
    int work_w = work.right - work.left, work_h = work.bottom - work.top;
    int mw = 0, mh = 0, cw = 0, ch = 0;
    slit__popup_fit_size(NULL, w->d.width_dip, w->d.height_dip, w->dpi, work_w, work_h, &mw, &mh);
    slit__panel *p = &w->panel;
    slit__panel_layout(p, &w->port, (slit__rect){ 0, 0, mw, mh });
    slit__popup_fit_size(p, w->d.width_dip, w->d.height_dip, w->dpi, work_w, work_h, &cw, &ch);
    int ow = cw, oh = ch;
    if (w->d.kind == SLIT_GUI_PANEL) {
        RECT adj = { 0, 0, cw, ch };
        AdjustWindowRectEx(&adj, kinds[0].style, FALSE, 0);
        ow = adj.right - adj.left; oh = adj.bottom - adj.top;
    }
    slit__rect pos = slit__place_popup((slit__rect){ anchor.left, anchor.top, anchor.right, anchor.bottom },
                                       ow, oh, (slit__rect){ work.left, work.top, work.right, work.bottom });
    SetWindowPos(w->hwnd, z, pos.l, pos.t, pos.r - pos.l, pos.b - pos.t, zf | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (slit__life_alive(&w->life) && w->hwnd) {
        RECT cr; GetClientRect(w->hwnd, &cr);
        back_buffer(w, cr.right, cr.bottom);
        layout(w);
        InvalidateRect(w->hwnd, NULL, FALSE);
    }
    slit_gui_status out_st = slit__life_alive(&w->life) ? SLIT_GUI_OK : SLIT_GUI_E_STATE;
    win_release(w);
    return out_st;
}

slit_gui_status slit_gui_show(slit__win *w) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if (w->describing) return SLIT_GUI_E_STATE;
    slit__life_retain(&w->life);
    int dpi = dpi_of(w->hwnd);
    if (dpi != w->dpi) { w->dpi = dpi; make_fonts(w); }
    read_look(w);
    rebuild(w);
    if (slit__life_alive(&w->life) && w->hwnd)
        ShowWindow(w->hwnd, is_interactive_host(w->d.kind) ? SW_SHOW : SW_SHOWNOACTIVATE);
    slit_gui_status out_st = slit__life_alive(&w->life) ? SLIT_GUI_OK : SLIT_GUI_E_STATE;
    win_release(w);
    return out_st;
}

slit_gui_status slit_gui_hide(slit__win *w) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    ShowWindow(w->hwnd, SW_HIDE);
    return SLIT_GUI_OK;
}

bool slit_gui_visible(const slit__win *w) { return check_win(w) == SLIT_GUI_OK && IsWindowVisible(w->hwnd); }

static slit_gui_status win_alloc_init(const slit_gui_desc *d, int has_owner, const slit__desc_spec *dn_in,
                                      slit__desc_spec *dn_out, slit__win **out) {
    (void)has_owner;
    slit__win_arena_plan pl;
    if (slit__win_arena_calc(sizeof(slit__win), dn_in->max_boxes, dn_in->text_units, &pl) < 0) return SLIT_GUI_E_ARG;
    unsigned char *mem = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, pl.total_bytes);   /* one block (D13) */
    if (!mem) return SLIT_GUI_E_SYSTEM;
    slit__arena a; slit__panel pan = { 0 }; wchar_t *txt = NULL;
    slit__arena_init(&a, mem, pl.total_bytes);
    slit__win *w = slit__win_arena_bind(&a, sizeof *w, &pl, &pan, &txt);
    if (!w) { HeapFree(GetProcessHeap(), 0, mem); return SLIT_GUI_E_SYSTEM; }

    w->d = *d;
    w->d.font_dip = dn_in->font_dip; w->d.width_dip = dn_in->width_dip; w->d.height_dip = dn_in->height_dip;
    w->d.max_boxes = dn_in->max_boxes; w->d.text_units = dn_in->text_units;
    w->d.edit_lines = dn_in->edit_lines; w->d.multi_lines = dn_in->multi_lines;
    w->max_boxes = pl.max_boxes; w->text_cap = pl.text_cap; w->text = txt;
    w->panel = pan;
    w->panel.edit_lines = dn_in->edit_lines; w->panel.multi_lines = dn_in->multi_lines;
    w->panel.unicode = (dn_in->flags & SLIT_GUI_UNICODE_GLYPHS) != 0; w->panel.look = &w->look;
    slit__panel_init(&w->panel);
    w->thread = GetCurrentThreadId();
    slit__life_init(&w->life);
    w->port = (slit__port){ w, g_fill, g_text, NULL, g_clip, g_measure, g_fit, g_clock, g_timer,
                            g_edit_open, g_edit_text, g_edit_close };
    w->mdc = CreateCompatibleDC(NULL);
    if (!w->mdc) { win_release(w); return SLIT_GUI_E_SYSTEM; }
    read_look(w);
    *dn_out = *dn_in;
    *out = w;
    return SLIT_GUI_OK;
}

slit_gui_status slit_gui_attach(HWND hwnd, const slit_gui_desc *d, slit__win **out) {
    if (!hwnd || !IsWindow(hwnd) || !d || !out) return SLIT_GUI_E_ARG;
    *out = NULL;
    if (GetWindowThreadProcessId(hwnd, NULL) != GetCurrentThreadId()) return SLIT_GUI_E_THREAD;
    int has_owner = d->owner != NULL || GetParent(hwnd) != NULL || GetWindow(hwnd, GW_OWNER) != NULL ||
                    (GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD) != 0;
    slit__desc_spec in = { d->kind, d->describe != NULL, has_owner, d->flags,
                           d->font_dip, d->width_dip, d->height_dip, d->max_boxes, d->text_units,
                           d->edit_lines, d->multi_lines };
    slit__desc_spec dn;
    if (slit__desc_normalize(&in, &dn) < 0) return SLIT_GUI_E_ARG;
    slit__win *w = NULL;
    slit_gui_status st = win_alloc_init(d, has_owner, &dn, &dn, &w);
    if (st != SLIT_GUI_OK) return st;
    w->hwnd = hwnd; w->owned_hwnd = 0;
    slit__life_attach(&w->life);
    no_ime(hwnd);
    w->dpi = dpi_of(hwnd); make_fonts(w);
    RECT cr; GetClientRect(hwnd, &cr);
    back_buffer(w, cr.right, cr.bottom);
    if (slit__life_alive(&w->life)) rebuild(w);
    if (!slit__life_alive(&w->life)) { win_release(w); return SLIT_GUI_E_STATE; }
    win_release(w);
    *out = w;
    return SLIT_GUI_OK;
}

slit_gui_status slit_gui_detach(slit__win *w) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if (w->describing || w->owned_hwnd) return SLIT_GUI_E_STATE;
    slit__life_retain(&w->life);
    g_edit_close(w);
    w->hwnd = NULL;
    slit__life_detach(&w->life);
    win_release(w);
    return SLIT_GUI_OK;
}

slit_gui_status slit_gui_create(const slit_gui_desc *d, slit__win **out) {
    static volatile LONG cls_ok;
    if (!d || !out) return SLIT_GUI_E_ARG;
    *out = NULL;
    slit__desc_spec in = { d->kind, d->describe != NULL, d->owner != NULL, d->flags,
                           d->font_dip, d->width_dip, d->height_dip, d->max_boxes, d->text_units,
                           d->edit_lines, d->multi_lines };
    slit__desc_spec dn;
    if (slit__desc_normalize(&in, &dn) < 0) return SLIT_GUI_E_ARG;
    if (dn.kind == SLIT_GUI_CHILD && (!d->owner || !IsWindow(d->owner))) return SLIT_GUI_E_ARG;

    HINSTANCE inst = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)(const void *)win_proc, &inst) || !inst)
        inst = GetModuleHandleW(NULL);
    if (!InterlockedCompareExchange(&cls_ok, 0, 0)) {
        WNDCLASSW wc = { 0, win_proc, 0, 0, inst, NULL, LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), NULL, NULL, L"SlitGUI" };
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return SLIT_GUI_E_SYSTEM;
        InterlockedExchange(&cls_ok, 1);
    }

    slit__win *w = NULL;
    slit_gui_status st = win_alloc_init(d, d->owner != NULL, &dn, &dn, &w);
    if (st != SLIT_GUI_OK) return st;
    w->owned_hwnd = 1;
    int cx = dn.kind == SLIT_GUI_PANEL ? CW_USEDEFAULT : 0, cy = dn.kind == SLIT_GUI_PANEL ? CW_USEDEFAULT : 0;
    int cw = dn.kind == SLIT_GUI_PANEL ? 100 : dn.kind == SLIT_GUI_CHILD ? 0 : 1;
    int ch = dn.kind == SLIT_GUI_PANEL ? 100 : dn.kind == SLIT_GUI_CHILD ? 0 : 1;
    HWND h = CreateWindowExW(kinds[dn.kind].ex, L"SlitGUI", d->title ? d->title : L"", kinds[dn.kind].style,
                             cx, cy, cw, ch, d->owner, NULL, inst, w);
    if (!h) { slit__life_detach(&w->life); win_release(w); return SLIT_GUI_E_SYSTEM; }
    if (dn.kind == SLIT_GUI_OVERLAY) SetLayeredWindowAttributes(h, 0, 235, LWA_ALPHA);
    no_ime(h);
    w->dpi = dpi_of(h); make_fonts(w);
    if (dn.kind == SLIT_GUI_PANEL) {
        RECT r = { 0, 0, slit__px(dn.width_dip, w->dpi), slit__px(dn.height_dip, w->dpi) };
        AdjustWindowRectEx(&r, kinds[0].style, FALSE, 0);
        SetWindowPos(h, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (slit__life_alive(&w->life)) rebuild(w);
        if (slit__life_alive(&w->life) && w->hwnd) ShowWindow(h, SW_SHOW);
    } else if (dn.kind == SLIT_GUI_CHILD) {
        if (dn.width_dip > 0 && dn.height_dip > 0)
            SetWindowPos(h, NULL, 0, 0, slit__px(dn.width_dip, w->dpi), slit__px(dn.height_dip, w->dpi),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (slit__life_alive(&w->life) && w->hwnd) {
            RECT cr; GetClientRect(h, &cr);
            back_buffer(w, cr.right, cr.bottom);
            rebuild(w);
        }
    }
    if (!slit__life_alive(&w->life)) { win_release(w); return SLIT_GUI_E_STATE; }
    win_release(w);
    *out = w;
    return SLIT_GUI_OK;
}
