/* L1 for GDI and the L3 window behind the public header (RFC-0001 D6a, D8, D10, D11, H6-H8;
 * RFC-0002). One window class; the panel inside; the edit area as a native EDIT. No C runtime. */
#include "../slit_gui.h"
#include "win_core.h"
#include "mod_api.h"
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif
typedef slit_gui_win slit__win;

struct slit_gui_win {
    HWND hwnd, edit; WNDPROC edit_old; unsigned edit_flags;
    slit__rect edit_rect;
    slit_gui_desc d;
    DWORD thread, ime_ext_at; int full;
    slit__port port; slit__panel panel; slit__look look;
    HDC mdc; HBITMAP back, back_old; int back_w, back_h;
    HFONT font[SLIT__FONT_COUNT];
    int dpi, theme, ime_note, ime_ext, in_key, committing, setting_edit, describing, closing, owned_hwnd;
    int focus_seen;                         /* the first keyboard focus opens a focused EDIT box */
    slit__life life; int wheel_acc, hwheel_acc, tracking_mouse, alt_used, win_drag;
    POINT drag_pt; RECT drag_win;
    slit__win *dd;
    int dd_id, dd_index, dd_min, dd_max, dd_val, dd_width_dip, dd_need_boxes;
    const wchar_t *const *dd_choices;
    int max_boxes, text_cap, text_used;
    wchar_t *text, status[128];
    const slit__uia_ops *uia_ops;
    void *uia_ctx;
    const slit__hook_ops *hook_ops;
    void *hook_ctx;
};

static const struct { DWORD style, ex; } kinds[4] = {
    [SLIT_GUI_PANEL]   = { WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 0 },
    [SLIT_GUI_POPUP]   = { WS_POPUP | WS_CLIPCHILDREN, WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW },
    [SLIT_GUI_OVERLAY] = { WS_POPUP, WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT },
    [SLIT_GUI_CHILD]   = { WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP, 0 },
};
static int is_focusable_popup(const slit__win *w) {
    return w->d.kind == SLIT_GUI_POPUP && (w->d.flags & SLIT_GUI_FOCUSABLE);
}
static int is_interactive_host(const slit__win *w) {
    return w->d.kind == SLIT_GUI_PANEL || w->d.kind == SLIT_GUI_CHILD || is_focusable_popup(w);
}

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
    else if (flags & SLIT__TEXT_RIGHT) f |= DT_RIGHT;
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

static void uia_notify(slit__win *w) {
    if (w->uia_ops && w->uia_ops->notify && slit__life_alive(&w->life)) w->uia_ops->notify(w->uia_ctx);
}
static void uia_destroy(slit__win *w, HWND h) {
    if (!w->uia_ops) return;
    void (*fn)(void *, void *) = w->uia_ops->destroy;
    void *ctx = w->uia_ctx;
    w->uia_ops = NULL; w->uia_ctx = NULL;
    if (fn) fn(ctx, h);
}
static void hook_show(slit__win *w, int vis) {
    if (w->hook_ops && w->hook_ops->show && slit__life_alive(&w->life)) w->hook_ops->show(w->hook_ctx, vis);
}
static void hook_destroy(slit__win *w) {
    if (!w->hook_ops) return;
    void (*fn)(void *) = w->hook_ops->destroy;
    void *ctx = w->hook_ctx;
    w->hook_ops = NULL; w->hook_ctx = NULL;
    if (fn) fn(ctx);
}
static void back_buffer(slit__win *w, int cw, int ch);
static void win_release(slit__win *w) {
    if (!w || !slit__life_release(&w->life)) return;
    hook_destroy(w);
    uia_destroy(w, w->hwnd);
    back_buffer(w, 0, 0);
    if (w->mdc) SelectObject(w->mdc, GetStockObject(SYSTEM_FONT));
    for (int k = 0; k < SLIT__FONT_COUNT; k++)
        if (w->font[k]) { DeleteObject(w->font[k]); w->font[k] = NULL; }
    if (w->mdc) { DeleteDC(w->mdc); w->mdc = NULL; }
    HeapFree(GetProcessHeap(), 0, w);
}

static void scrub_w(wchar_t *p, int n) {
    volatile wchar_t *vp = p;
    for (int k = 0; k < n; k++) vp[k] = 0;
}

static LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM wp, LPARAM lp);
static void g_edit_open(void *ctx, slit__rect r, const wchar_t *s, int n, unsigned flags) {
    slit__win *w = ctx;
    if (!w || !slit__life_alive(&w->life) || !w->hwnd) return;
    if (!(flags & SLIT__EDIT_MULTILINE) && w->mdc && w->font[SLIT__FONT_NORMAL]) {
        SelectObject(w->mdc, w->font[SLIT__FONT_NORMAL]);
        TEXTMETRICW tm;
        if (GetTextMetricsW(w->mdc, &tm) && tm.tmHeight > 0 && (r.b - r.t) > tm.tmHeight) {
            r.t += ((r.b - r.t) - tm.tmHeight) / 2;
            r.b = r.t + tm.tmHeight;
        }
    }
    wchar_t stack_buf[512], *saved = NULL;
    int saved_n = 0, saved_focus = 0, mask_copy = ((flags | w->edit_flags) & SLIT__EDIT_MASKED) != 0;
    DWORD sel_s = 0, sel_e = 0;
    if (w->edit && flags != w->edit_flags) {
        if (!s) {
            saved_focus = (GetFocus() == w->edit);
            SendMessageW(w->edit, EM_GETSEL, (WPARAM)&sel_s, (LPARAM)&sel_e);
            int cur_n = GetWindowTextLengthW(w->edit);
            if (cur_n >= 0 && (SIZE_T)cur_n < (~(SIZE_T)0) / sizeof(wchar_t) - 1) {
                saved = cur_n < (int)(sizeof stack_buf / sizeof *stack_buf)
                      ? stack_buf
                      : HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)cur_n + 1) * sizeof *saved);
                if (saved) saved_n = GetWindowTextW(w->edit, saved, cur_n + 1);
            }
        }
        DestroyWindow(w->edit);
        w->edit = NULL;
        w->edit_rect = (slit__rect){ 0, 0, 0, 0 };
    }
    if (!w->edit) {
        DWORD st = WS_CHILD | WS_VISIBLE;
        if (flags & SLIT__EDIT_MULTILINE) {
            st |= ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL;
            if (flags & SLIT__EDIT_NOWRAP) st |= ES_AUTOHSCROLL | WS_HSCROLL;
        } else {
            st |= ES_AUTOHSCROLL;
            if (flags & SLIT__EDIT_MASKED) st |= ES_PASSWORD;
        }
        w->edit = CreateWindowExW(0, L"EDIT", L"", st, r.l, r.t, r.r - r.l, r.b - r.t, w->hwnd, NULL,
                                  (HINSTANCE)GetWindowLongPtrW(w->hwnd, GWLP_HINSTANCE), NULL);
        if (!w->edit) {
            if (saved) {
                if (mask_copy) scrub_w(saved, saved_n);
                if (saved != stack_buf) HeapFree(GetProcessHeap(), 0, saved);
            }
            return;
        }
        w->edit_flags = flags;
        w->edit_rect = r;
        SendMessageW(w->edit, WM_SETFONT, (WPARAM)w->font[SLIT__FONT_NORMAL], 0);
        if (!(flags & SLIT__EDIT_MULTILINE) && (flags & SLIT__EDIT_MASKED))
            SendMessageW(w->edit, EM_SETPASSWORDCHAR, (WPARAM)L'\x2022', 0);
        int margin = (flags & SLIT__EDIT_MULTILINE) ? 2 : 1;
        SendMessageW(w->edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin));
        w->edit_old = (WNDPROC)GetWindowLongPtrW(w->edit, GWLP_WNDPROC);
        SetWindowLongPtrW(w->edit, GWLP_USERDATA, (LONG_PTR)w);
        SetWindowLongPtrW(w->edit, GWLP_WNDPROC, (LONG_PTR)edit_proc);
    } else if (r.l != w->edit_rect.l || r.t != w->edit_rect.t || r.r != w->edit_rect.r || r.b != w->edit_rect.b) {
        w->edit_rect = r;
        MoveWindow(w->edit, r.l, r.t, r.r - r.l, r.b - r.t, TRUE);
    }
    if (saved) {
        saved[saved_n] = 0;
        w->setting_edit = 1;
        SetWindowTextW(w->edit, saved);
        w->setting_edit = 0;
        if (mask_copy) scrub_w(saved, saved_n);
        if (saved != stack_buf) HeapFree(GetProcessHeap(), 0, saved);
        SendMessageW(w->edit, EM_SETSEL, (WPARAM)sel_s, (LPARAM)sel_e);
        if (saved_focus) SetFocus(w->edit);
    } else if (s && n >= 0 && (SIZE_T)n < (~(SIZE_T)0) / sizeof(wchar_t) - 1) {
        wchar_t *z = stack_buf;
        if (n >= (int)(sizeof stack_buf / sizeof *stack_buf))
            z = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)n + 1) * sizeof *z);
        if (z) {
            for (int k = 0; k < n; k++) z[k] = s[k];
            z[n] = 0;
            w->setting_edit = 1;
            SetWindowTextW(w->edit, z);
            w->setting_edit = 0;
            if (mask_copy) scrub_w(z, n);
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
    HWND e = w->edit; w->edit = NULL; w->edit_flags = 0;
    w->edit_rect = (slit__rect){ 0, 0, 0, 0 };
    if (!w->life.destroyed && w->hwnd && GetFocus() == e) SetFocus(w->hwnd);
    DestroyWindow(e);
}

/* ---- look, fonts, metrics ---- */
static void *resolve_proc(void *volatile *slot, const wchar_t *dll, const char *name, int load);
void slit__dwm_dark(void *hwnd, int dark) {
    HWND h = hwnd;
    if (!h || (GetWindowLongW(h, GWL_STYLE) & WS_CHILD)) return;
    typedef HRESULT (WINAPI *fn_t)(HWND, DWORD, const void *, DWORD);
    static void *volatile slot;
    fn_t fn = (fn_t)resolve_proc(&slot, L"dwmapi.dll", "DwmSetWindowAttribute", 1);
    if (!fn) return;
    BOOL on = dark ? TRUE : FALSE;
    if (fn(h, 20, &on, sizeof on) != 0) fn(h, 19, &on, sizeof on);
}
int slit__system_look(slit__look *out, int theme, int palette) {
    HIGHCONTRASTW hc = { sizeof hc, 0, 0 };
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        unsigned *c = out->c;                    /* D10: the system's colours */
        c[SLIT__C_BG] = c[SLIT__C_BG2] = c[SLIT__C_BG3] = c[SLIT__C_EDIT_BG] = rgbof(GetSysColor(COLOR_WINDOW));
        c[SLIT__C_FG] = c[SLIT__C_MUTED] = c[SLIT__C_LINE] = c[SLIT__C_DANGER] =
            c[SLIT__C_SUCCESS] = c[SLIT__C_WARN] = rgbof(GetSysColor(COLOR_WINDOWTEXT));
        c[SLIT__C_ACCENT] = c[SLIT__C_SELECT] = c[SLIT__C_RING] = rgbof(GetSysColor(COLOR_HIGHLIGHT));
        c[SLIT__C_ON_ACCENT] = rgbof(GetSysColor(COLOR_HIGHLIGHTTEXT));
        return 0;
    }
    int light = 1;
    if (theme == SLIT_GUI_THEME_LIGHT) light = 1;
    else if (theme == SLIT_GUI_THEME_DARK) light = 0;
    else {
        DWORD v = 1, sz = sizeof v;              /* a missing value means light */
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &sz);
        light = v != 0;
    }
    *out = slit__looks[(unsigned)palette < SLIT__P_COUNT ? palette : 0][!light];
    return !light;
}
static void read_look(slit__win *w) {
    slit__dwm_dark(w->hwnd, slit__system_look(&w->look, w->theme, (int)w->d.palette));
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
    return is_interactive_host(w);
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
slit__panel *slit__win_panel(slit__win *w) {
    return check_win(w) == SLIT_GUI_OK ? &w->panel : NULL;
}
slit__panel *slit__win_idle_panel(slit__win *w) {
    return check_win(w) == SLIT_GUI_OK && !w->describing ? &w->panel : NULL;
}
int slit__win_check(const slit_gui_win *w) { return (int)check_win(w); }
void *slit__win_hwnd(const slit_gui_win *w) { return slit_gui_hwnd(w); }
void *slit__win_uia_ctx(const slit_gui_win *w) { return w ? w->uia_ctx : NULL; }
void slit__win_set_uia(slit_gui_win *w, const slit__uia_ops *ops, void *ctx) {
    if (!w) return;
    w->uia_ops = ops; w->uia_ctx = ctx;
}
void *slit__win_hook_ctx(const slit_gui_win *w) { return w ? w->hook_ctx : NULL; }
void slit__win_set_hook(slit_gui_win *w, const slit__hook_ops *ops, void *ctx) {
    if (!w) return;
    w->hook_ops = ops; w->hook_ctx = ctx;
}
static void after(slit__win *w, int consumed, const slit__event *e);
void slit__win_route_key(slit__win *w, unsigned vk, unsigned m) {
    if (check_win(w) != SLIT_GUI_OK || w->describing) return;
    slit__life_retain(&w->life);
    slit__event e = { 0 };
    if (slit__panel_key(&w->panel, &w->port, vk, m, &e)) after(w, 1, &e);
    else if (vk == VK_ESCAPE && w->owned_hwnd && w->d.kind == SLIT_GUI_POPUP) slit_gui_hide(w);
    win_release(w);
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
                    .step = g->step, .group = g->group, .choices = g->choices, .buf = g->buf, .cap = g->cap,
                    .accept = g->accept };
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
    slit__edit_commit_if_gone(p, &was, open, &w->port, e);
}
static void rebuild(slit__win *w) {
    if (w->dd && slit_gui_visible(w->dd)) slit_gui_hide(w->dd);
    for (int depth = 0; depth < 8 && slit__life_alive(&w->life); depth++) {
        slit__event e;
        describe_only(w, &e);
        if (!slit__life_alive(&w->life)) return;
        layout(w);                               /* closes the area if its box is gone */
        if (!slit__life_alive(&w->life)) return;
        InvalidateRect(w->hwnd, NULL, FALSE);
        if (!e.kind || !deliver(w, &e) || !slit__life_alive(&w->life)) break;
    }
    uia_notify(w);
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
static void refresh_look(slit__win *w) {
    read_look(w);
    InvalidateRect(w->hwnd, NULL, FALSE);
    if (w->edit) InvalidateRect(w->edit, NULL, TRUE);
    if (w->dd && slit__life_alive(&w->dd->life)) {
        w->dd->theme = w->theme;
        w->dd->d.palette = w->d.palette;
        refresh_look(w->dd);
    }
}
static void sync_surface(slit__win *w, int do_rebuild) {
    if (!slit__life_alive(&w->life) || !w->hwnd) return;
    RECT cr; GetClientRect(w->hwnd, &cr);
    back_buffer(w, cr.right, cr.bottom);
    if (do_rebuild) rebuild(w);
    else { layout(w); InvalidateRect(w->hwnd, NULL, FALSE); }
}
static void maybe_capture(slit__win *w, HWND h) {
    if (w->panel.drag || w->panel.edit_btn_press || w->panel.pressed >= 0 ||
        w->panel.press_sb != SLIT__HIT_NONE || w->panel.press_hsb != SLIT__HIT_NONE) SetCapture(h);
}
slit_gui_status slit_gui_set_theme(slit__win *w, slit_gui_theme theme) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if (theme < SLIT_GUI_THEME_SYSTEM || theme > SLIT_GUI_THEME_DARK) return SLIT_GUI_E_ARG;
    w->theme = theme;
    refresh_look(w);
    return SLIT_GUI_OK;
}
slit_gui_status slit_gui_set_palette(slit__win *w, slit_gui_palette palette) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    if ((unsigned)palette >= SLIT__P_COUNT) return SLIT_GUI_E_ARG;
    w->d.palette = palette;
    refresh_look(w);
    return SLIT_GUI_OK;
}
slit_gui_status slit_gui_close(slit__win *w) {   /* after the current message: never frees w under a caller */
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    return PostMessageW(w->hwnd, WM_CLOSE, 0, 0) ? SLIT_GUI_OK : SLIT_GUI_E_SYSTEM;
}
HWND slit_gui_hwnd(const slit__win *w) { return (w && slit__life_alive(&w->life)) ? w->hwnd : NULL; }
int slit_gui_px(const slit__win *w, int dip) { return slit__px(dip, w ? w->dpi : 96); }
bool slit_gui_box_rect(const slit__win *w, int id, int index, RECT *out_rect) {
    if (!out_rect) return false;
    *out_rect = (RECT){ 0, 0, 0, 0 };
    if (check_win(w) != SLIT_GUI_OK) return false;
    slit__rect r;
    if (!slit__panel_find_box_rect(&w->panel, id, index, &r)) return false;
    *out_rect = (RECT){ r.l, r.t, r.r, r.b };
    return true;
}

static unsigned mods(void) {
    return (GetKeyState(VK_SHIFT) < 0 ? SLIT__M_SHIFT : 0) | (GetKeyState(VK_CONTROL) < 0 ? SLIT__M_CTRL : 0) |
           (GetKeyState(VK_MENU) < 0 ? SLIT__M_ALT : 0) |
           ((GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) ? SLIT__M_WIN : 0);
}
static void after(slit__win *w, int consumed, const slit__event *e) {
    if (!slit__life_alive(&w->life)) return;
    if (e->kind && deliver(w, e)) { if (slit__life_alive(&w->life)) rebuild(w); }
    else if (consumed && slit__life_alive(&w->life) && w->hwnd) { InvalidateRect(w->hwnd, NULL, FALSE); uia_notify(w); }
}

void slit__win_after(slit__win *w, const slit__event *e) {   /* modules: deliver, then repaint */
    if (check_win(w) != SLIT_GUI_OK) return;
    slit__life_retain(&w->life);
    after(w, 1, e);
    win_release(w);
}

static void dd_describe(slit_gui_win *ddw, void *u) {
    slit__win *w = u;
    if (!w || !slit__life_alive(&w->life) || !w->dd_choices || w->dd_max < w->dd_min) return;
    unsigned count = (unsigned)w->dd_max - (unsigned)w->dd_min;
    if (count > 255u) count = 255u;
    for (unsigned k = 0; k <= count; k++) {
        int val = (int)((unsigned)w->dd_min + k);
        unsigned fl = SLIT_GUI_ALIGN_LEFT | (val == w->dd_val ? SLIT_GUI_DEFAULT : 0u);
        slit_gui_put(ddw, &(slit_gui_box){
            .id = 1, .index = (int)k, .text = w->dd_choices[k], .len = -1,
            .behaviour = SLIT_GUI_B_PRESS, .flags = fl, .width = w->dd_width_dip
        });
        if (k < count) slit_gui_break(ddw);
    }
}

static bool dd_on_event(slit_gui_win *ddw, const slit_gui_event *e, void *u) {
    slit__win *w = u;
    slit_gui_hide(ddw);
    if (!w || !slit__life_alive(&w->life)) return false;
    int nv = (int)((unsigned)w->dd_min + (unsigned)e->index);
    slit__life_retain(&w->life);
    for (int i = 0; i < w->panel.n; i++) {
        slit__box *bx = &w->panel.box[i];
        if (bx->behaviour == SLIT__B_PICK && bx->form == SLIT__PICK_CHOICE &&
            bx->id == w->dd_id && bx->index == w->dd_index) {
            bx->value = nv;
            break;
        }
    }
    if (nv != w->dd_val) {
        slit__event ev = { SLIT__B_PICK, w->dd_id, w->dd_index, nv, 0 };
        after(w, 1, &ev);
    } else if (slit__life_alive(&w->life) && w->hwnd) {
        InvalidateRect(w->hwnd, NULL, FALSE);
    }
    win_release(w);
    return false;
}

static void dd_on_close(slit_gui_win *ddw, void *u) {
    slit__win *w = u;
    if (w && w->dd == ddw) w->dd = NULL;
}

static int dd_open(slit__win *w, int b) {
    if (!w || !slit__life_alive(&w->life) || b < 0 || b >= w->panel.n) return 0;
    const slit__box *bx = &w->panel.box[b];
    if (!slit__box_focusable(bx) || bx->behaviour != SLIT__B_PICK ||
        bx->form != SLIT__PICK_CHOICE || !bx->choices || bx->max < bx->min)
        return 0;
    if (w->dd && slit_gui_visible(w->dd) && w->dd_id == bx->id && w->dd_index == bx->index) {
        slit_gui_hide(w->dd);
        return 1;
    }
    slit__rect br;
    if (!slit__panel_box_rect(&w->panel, b, &br)) return 0;
    int vy = (br.b - br.t >= 24) ? 2 : (br.b - br.t >= 21) ? 1 : 0;
    br.t += vy; br.b -= vy;
    POINT p1 = { br.l, br.t }, p2 = { br.r, br.b };
    ClientToScreen(w->hwnd, &p1); ClientToScreen(w->hwnd, &p2);
    RECT anchor = { p1.x, p1.y, p2.x, p2.y };

    unsigned count = (unsigned)bx->max - (unsigned)bx->min;
    if (count > 255u) count = 255u;
    int nitems = (int)count + 1;
    int need = nitems * 2 + 4;
    int dpi = w->dpi > 0 ? w->dpi : 96;
    int box_dip = ((br.r - br.l) * 96 + dpi / 2) / dpi;
    if (box_dip < 100) box_dip = 100;
    int row_dip = ((w->panel.m.line_h > 0 ? w->panel.m.line_h : 22) * 96 + dpi / 2) / dpi;
    int h_dip = nitems > 8 ? (8 * row_dip + 10) : 0;

    w->dd_id = bx->id; w->dd_index = bx->index;
    w->dd_min = bx->min; w->dd_max = bx->max; w->dd_val = bx->value;
    w->dd_choices = bx->choices; w->dd_width_dip = box_dip;

    if (w->dd && (w->dd_need_boxes < need || !slit__life_alive(&w->dd->life))) {
        slit__win *old = w->dd; w->dd = NULL;
        if (slit__life_alive(&old->life) && old->hwnd) DestroyWindow(old->hwnd);
    }
    if (!w->dd) {
        slit_gui_desc dd_desc = {
            .kind = SLIT_GUI_POPUP, .owner = w->hwnd,
            .describe = dd_describe, .on_event = dd_on_event, .on_close = dd_on_close, .user = w,
            .flags = SLIT_GUI_COMPACT | SLIT_GUI_FOCUSABLE | (w->d.flags & SLIT_GUI_UNICODE_GLYPHS),
            .font_dip = w->d.font_dip,
            .width_dip = 0, .height_dip = h_dip,
            .max_boxes = need < 64 ? 64 : need,
        };
        if (slit_gui_create(&dd_desc, &w->dd) != SLIT_GUI_OK) return 0;
        w->dd_need_boxes = need < 64 ? 64 : need;
    } else {
        w->dd->d.width_dip = 0;
        w->dd->d.height_dip = h_dip;
    }
    int sel = (bx->value >= bx->min && bx->value <= bx->max) ? (int)((unsigned)bx->value - (unsigned)bx->min) : 0;
    w->dd->panel.focus = sel * 2;
    w->dd->panel.fid = 1;
    w->dd->panel.findex = sel;
    w->dd->panel.top = 0;
    w->dd->theme = w->theme; w->dd->d.palette = w->d.palette;
    slit_gui_show_at(w->dd, anchor);
    if (w->dd && slit__life_alive(&w->dd->life)) {
        slit__panel_reveal(&w->dd->panel, w->dd->panel.focus);
        if (w->dd->hwnd) InvalidateRect(w->dd->hwnd, NULL, FALSE);
    }
    return 1;
}

/* The native box's keys (D6, D6a): Enter, Esc, Tab (and Up, Down in one line) go to the router; an Esc that ends a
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
        if (wp == 'A' && (GetKeyState(VK_CONTROL) < 0) && (GetKeyState(VK_MENU) >= 0) && (GetKeyState(VK_SHIFT) >= 0)) {
            SendMessageW(h, EM_SETSEL, 0, -1);
            goto done;
        }
        if (wp == VK_TAB && multi && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0) {
            w->in_key++;                         /* Ctrl+Tab: a tab character in a multi-line box */
            SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)L"\t");
            w->in_key--;
            goto done;
        }
        if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || (!multi && (wp == VK_UP || wp == VK_DOWN))) {
            slit__event e;
            if (slit__panel_key(&w->panel, &w->port, (unsigned)wp, mods(), &e)) { after(w, 1, &e); goto done; }
        }
        goto call_in_key;
    case WM_CHAR:                                /* no beep, no stray character */
        if (wp == 0x01 || wp == 0x1B || wp == L'\t' || wp == 0x0A || (wp == L'\r' && !multi) ||
            ((w->edit_flags & SLIT__EDIT_MASKED) && (wp == 0x03 || wp == 0x18))) goto done;
        goto call_in_key;
    case WM_COPY:
        if (w->edit_flags & SLIT__EDIT_MASKED) goto done;
        break;
    case WM_CUT:
        if (w->edit_flags & SLIT__EDIT_MASKED) goto done;
        goto call_in_key;
    case WM_PASTE: case WM_CLEAR: case WM_UNDO:
    call_in_key:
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
    case WM_SHOWWINDOW: if (wp) read_look(w); hook_show(w, wp != 0); break;
    case WM_MOUSEACTIVATE:
        if (!is_interactive_host(w)) { res = MA_NOACTIVATE; handled = true; }
        break;
    case WM_ACTIVATE:
        if (is_focusable_popup(w) && LOWORD(wp) == WA_INACTIVE && (!w->edit || (HWND)lp != w->edit)) {
            ShowWindow(h, SW_HIDE);
            handled = true;
        }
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
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && w->panel.editing >= 0) {
            POINT pt;
            if (GetCursorPos(&pt) && ScreenToClient(h, &pt)) {
                int cm = slit__panel_edit_cursor(&w->panel, pt.x, pt.y);
                if (cm > 0) {
                    static const LPCWSTR ids[4] = {
                        (LPCWSTR)IDC_SIZEALL, (LPCWSTR)IDC_SIZEWE, (LPCWSTR)IDC_SIZENS, (LPCWSTR)IDC_SIZENWSE
                    };
                    SetCursor(LoadCursorW(NULL, ids[cm - 1]));
                    res = TRUE; handled = true;
                }
            }
        }
        break;
    case WM_GETOBJECT:
        if (w->uia_ops && w->uia_ops->getobject) {
            intptr_t r = 0;
            if (w->uia_ops->getobject(w->uia_ctx, h, (uintptr_t)wp, (intptr_t)lp, &r)) {
                res = (LRESULT)r; handled = true;
            }
        }
        break;
    case WM_SETFOCUS:
        if (w->edit && !w->committing) { SetFocus(w->edit); handled = true; }
        else if (!w->focus_seen && !w->describing && !w->committing &&
                 slit__panel_focus_open(&w->panel, &w->port)) {
            InvalidateRect(h, NULL, FALSE); handled = true;
        } else handled = w->owned_hwnd != 0;
        w->focus_seen = 1;
        if (!w->edit) uia_notify(w);
        break;
    case WM_COMMAND:
        if ((HWND)lp == w->edit && HIWORD(wp) == EN_CHANGE) {
            if (!w->in_key) { w->ime_ext = 1; w->ime_ext_at = GetTickCount(); }
            if (!w->setting_edit && !w->committing && w->panel.editing >= 0 && w->panel.editing < w->panel.n) {
                slit__box *eb = &w->panel.box[w->panel.editing];
                if ((eb->flags & SLIT__BF_EDIT_LIVE) && eb->buf && eb->cap > 0) {
                    int got = GetWindowTextW(w->edit, eb->buf, eb->cap);
                    slit__event le = { 0 };
                    if (slit__panel_edit_live(&w->panel, eb->buf, got, &le)) after(w, 0, &le);
                }
            }
            handled = true;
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
        if (w->panel.capturing >= 0) {
            if (wp != VK_PROCESSKEY) {
                int c = slit__panel_capture_key(&w->panel, (unsigned)wp, mods(), 0, (int)((lp >> 24) & 1L), &e);
                if (c) after(w, 1, &e);
            }
            res = 0; handled = true;
            break;
        }
        if (wp == VK_PROCESSKEY) break;
        if (m == WM_SYSKEYDOWN && wp == VK_MENU) {
            if (!(lp & (1L << 30))) w->alt_used = 0;
            if (slit__panel_alt(&w->panel, 1)) InvalidateRect(h, NULL, FALSE);
            break;
        }
        int f = w->panel.focus;
        int is_ch = (w->panel.editing < 0 && f >= 0 && f < w->panel.n &&
                     w->panel.box[f].behaviour == SLIT__B_PICK &&
                     w->panel.box[f].form == SLIT__PICK_CHOICE &&
                     slit__box_focusable(&w->panel.box[f]));
        if (is_ch && ((m == WM_KEYDOWN && (wp == VK_SPACE || wp == VK_RETURN || wp == VK_F4)) ||
                      (m == WM_SYSKEYDOWN && wp == VK_DOWN))) {
            if (m == WM_SYSKEYDOWN) w->alt_used = 1;
            w->panel.show_keys = 0;
            InvalidateRect(h, NULL, FALSE);
            if (dd_open(w, f)) { handled = true; break; }
        }
        int c = slit__panel_key(&w->panel, &w->port, (unsigned)wp, mods(), &e);
        if (c) { if (m == WM_SYSKEYDOWN) w->alt_used = 1; after(w, 1, &e); handled = true; break; }
        if (w->owned_hwnd && wp == VK_ESCAPE) {
            if (is_focusable_popup(w) || (w->d.kind == SLIT_GUI_CHILD && (w->d.flags & SLIT_GUI_FOCUSABLE))) {
                slit_gui_hide(w);
                handled = true;
            } else if (w->d.kind != SLIT_GUI_CHILD) {
                PostMessageW(h, WM_CLOSE, 0, 0);
                handled = true;
            }
        }
        break;
    }
    case WM_CHAR: case WM_SYSCHAR:
        if (w->panel.capturing >= 0) { res = 0; handled = true; break; }
        if (m == WM_SYSCHAR && w->alt_used) { res = 0; handled = true; }
        break;
    case WM_SYSKEYUP: case WM_KEYUP:
        if (w->panel.capturing >= 0) {
            int c = slit__panel_capture_key(&w->panel, (unsigned)wp, mods(), 1, (int)((lp >> 24) & 1L), &e);
            if (c) after(w, 1, &e);
            res = 0; handled = true;
            break;
        }
        if (wp == VK_MENU) {
            int was_shown = w->panel.show_keys;
            if (slit__panel_alt(&w->panel, 0)) InvalidateRect(h, NULL, FALSE);
            if (w->alt_used || was_shown) { w->alt_used = 0; res = 0; handled = true; }
        }
        break;
    case WM_SYSCOMMAND:
        if (((wp & 0xFFF0) == SC_KEYMENU && lp == 0) ||
            (w->panel.capturing >= 0 && (wp & 0xFFF0) == SC_KEYMENU)) {
            res = 0; handled = true;
        }
        break;
    case WM_KILLFOCUS:
        w->alt_used = 0; w->win_drag = 0;
        slit__panel_capture_cancel(&w->panel);
        if (slit__panel_alt(&w->panel, 0) | slit__panel_cancel_press(&w->panel))
            InvalidateRect(h, NULL, FALSE);
        break;
    case WM_LBUTTONDOWN: {
        if (is_interactive_host(w) && !w->edit && GetFocus() != h) SetFocus(h);
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        int c = slit__panel_down(&w->panel, &w->port, x, y, &e);
        maybe_capture(w, h);
        if (!w->panel.drag && !w->panel.edit_btn_press && w->panel.pressed < 0 &&
            w->panel.press_sb == SLIT__HIT_NONE && w->panel.press_hsb == SLIT__HIT_NONE &&
            !c && w->d.kind == SLIT_GUI_POPUP && w->panel.editing < 0) {
            w->win_drag = 1; GetCursorPos(&w->drag_pt); GetWindowRect(h, &w->drag_win); SetCapture(h);
        }
        after(w, c, &e);
        if (slit__life_alive(&w->life) && w->panel.click_again) {   /* the commit is delivered: now the click */
            w->panel.click_again = 0;
            c = slit__panel_down(&w->panel, &w->port, x, y, &e);
            maybe_capture(w, h);
            after(w, c, &e);
        }
        if (slit__life_alive(&w->life) && w->edit && !w->panel.drag && !w->panel.edit_btn_press && GetFocus() != w->edit)
            SetFocus(w->edit);
        handled = true;
        break;
    }
    case WM_MOUSEMOVE: {
        if (w->win_drag) {
            POINT pt; GetCursorPos(&pt);
            SetWindowPos(h, NULL, w->drag_win.left + (pt.x - w->drag_pt.x),
                         w->drag_win.top + (pt.y - w->drag_pt.y), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            handled = true;
            break;
        }
        if (!w->tracking_mouse) {
            TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, h, 0 };
            if (TrackMouseEvent(&tme)) w->tracking_mouse = 1;
        }
        int c = slit__panel_move(&w->panel, &w->port, (short)LOWORD(lp), (short)HIWORD(lp), &e);
        if (c) { after(w, 1, &e); handled = true; } else handled = w->owned_hwnd != 0;
        break;
    }
    case WM_MOUSELEAVE:
        w->tracking_mouse = 0;
        if (slit__panel_hover_leave(&w->panel)) InvalidateRect(h, NULL, FALSE);
        handled = w->owned_hwnd != 0;
        break;
    case WM_LBUTTONUP: {
        bool had_cap = (GetCapture() == h);
        if (w->win_drag) { w->win_drag = 0; if (had_cap) ReleaseCapture(); handled = true; break; }
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp), pb = w->panel.pressed, c = 0;
        int open_dd = (pb >= 0 && pb < w->panel.n && w->panel.press_inside &&
                       w->panel.box[pb].behaviour == SLIT__B_PICK && w->panel.box[pb].form == SLIT__PICK_CHOICE);
        if (open_dd) {
            slit__rect br;
            open_dd = slit__panel_box_rect(&w->panel, pb, &br) && slit__rect_has(br, x, y);
        }
        if (open_dd) { c = slit__panel_cancel_press(&w->panel); slit__panel_hover(&w->panel, x, y); }
        else c = slit__panel_up(&w->panel, &w->port, x, y, &e);
        if (had_cap) ReleaseCapture();
        if (open_dd) { InvalidateRect(h, NULL, FALSE); dd_open(w, pb); }
        else after(w, c, &e);
        handled = c || open_dd || had_cap || w->owned_hwnd != 0;
        break;
    }
    case WM_CAPTURECHANGED:
        w->win_drag = 0;
        if (slit__panel_cancel_press(&w->panel)) InvalidateRect(h, NULL, FALSE);
        handled = w->owned_hwnd != 0;
        break;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
        int horiz = (m == WM_MOUSEHWHEEL) || ((GetKeyState(VK_SHIFT) < 0) && w->panel.has_hbar);
        int notches = slit__wheel_step(horiz ? &w->hwheel_acc : &w->wheel_acc, (short)HIWORD(wp), WHEEL_DELTA);
        int moved = notches && (horiz ? slit__panel_hwheel(&w->panel, m == WM_MOUSEHWHEEL ? notches : -notches)
                                      : slit__panel_wheel(&w->panel, notches));
        if (moved) { InvalidateRect(h, NULL, FALSE); handled = true; }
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
        if (w->dd) {
            slit__win *old = w->dd; w->dd = NULL;
            if (slit__life_alive(&old->life) && old->hwnd) DestroyWindow(old->hwnd);
        }
        hook_destroy(w);
        uia_destroy(w, h);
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
    default:
        if (w->hook_ops && w->hook_ops->msg && w->hook_ops->msg(w->hook_ctx, m, (uintptr_t)wp, (intptr_t)lp))
            handled = true;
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
        return DefWindowProcW(h, m, wp, lp);     /* it stores CREATESTRUCT.lpszName: the title */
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
    if (w->describing) return SLIT_GUI_E_STATE;
    int is_child = (w->d.kind == SLIT_GUI_CHILD);
    if (is_child && (!w->d.owner || !IsWindow(w->d.owner))) return SLIT_GUI_E_ARG;
    slit__life_retain(&w->life);
    HWND z = is_child ? HWND_TOP : (w->d.kind == SLIT_GUI_PANEL ? NULL : HWND_TOPMOST);
    UINT zf = is_child ? 0 : (w->d.kind == SLIT_GUI_PANEL ? SWP_NOZORDER : 0);
    RECT work = { 0, 0, 0, 0 };
    int dpi = 0;
    if (is_child) {
        GetClientRect(w->d.owner, &work);
        w->panel.framed = 1;
        dpi = dpi_of(w->d.owner);
    } else {
        HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { .cbSize = sizeof mi };
        if (mon && GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
        else SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        dpi = dpi_of_monitor(mon);
        if (dpi <= 0) {
            if (!IsWindowVisible(w->hwnd))
                SetWindowPos(w->hwnd, z, anchor.left, anchor.bottom, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | zf);
            dpi = slit__life_alive(&w->life) ? dpi_of(w->hwnd) : 0;
        }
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
    int activate = is_child ? ((w->d.flags & SLIT_GUI_FOCUSABLE) != 0) : is_interactive_host(w);
    UINT swp = zf | SWP_SHOWWINDOW | (activate ? 0u : SWP_NOACTIVATE);
    SetWindowPos(w->hwnd, z, pos.l, pos.t, pos.r - pos.l, pos.b - pos.t, swp);
    if (slit__life_alive(&w->life) && w->hwnd) {
        hook_show(w, 1);
        sync_surface(w, 0);
        if (activate) {
            if (!is_child) SetForegroundWindow(w->hwnd);
            SetFocus(w->hwnd);
        }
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
    sync_surface(w, 1);
    if (slit__life_alive(&w->life) && w->hwnd) {
        ShowWindow(w->hwnd, is_interactive_host(w) ? SW_SHOW : SW_SHOWNOACTIVATE);
        hook_show(w, 1);
    }
    slit_gui_status out_st = slit__life_alive(&w->life) ? SLIT_GUI_OK : SLIT_GUI_E_STATE;
    win_release(w);
    return out_st;
}

slit_gui_status slit_gui_hide(slit__win *w) {
    slit_gui_status st = check_win(w);
    if (st != SLIT_GUI_OK) return st;
    w->win_drag = 0;
    if (w->d.kind == SLIT_GUI_CHILD && w->d.owner && IsWindow(w->d.owner)) {
        if (GetFocus() == w->hwnd) SetFocus(w->d.owner);
    } else if (is_focusable_popup(w) && w->d.owner && IsWindow(w->d.owner)) {
        HWND cur = GetForegroundWindow(), foc = GetFocus();
        if (cur == w->hwnd || foc == w->hwnd) SetForegroundWindow(w->d.owner);
    }
    ShowWindow(w->hwnd, SW_HIDE);
    hook_show(w, 0);
    return SLIT_GUI_OK;
}

bool slit_gui_visible(const slit__win *w) { return check_win(w) == SLIT_GUI_OK && IsWindowVisible(w->hwnd); }

static slit_gui_status win_alloc_init(const slit_gui_desc *d, const slit__desc_spec *dn_in, slit__win **out) {
    if ((unsigned)d->palette >= SLIT__P_COUNT) return SLIT_GUI_E_ARG;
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
    w->panel.unicode = (dn_in->flags & SLIT_GUI_UNICODE_GLYPHS) != 0;
    w->panel.look = &w->look;
    slit__panel_init(&w->panel);
    w->panel.no_wrap = (dn_in->flags & SLIT_GUI_NO_WRAP) != 0;
    w->panel.tight = (dn_in->flags & SLIT_GUI_TIGHT) != 0;
    w->panel.inline_edit = (dn_in->flags & SLIT_GUI_INLINE_EDIT) != 0;
    w->panel.docked_edit = (dn_in->flags & SLIT_GUI_DOCKED_EDIT) != 0;
    w->panel.framed = (dn_in->kind == SLIT_GUI_POPUP);
    w->thread = GetCurrentThreadId();
    slit__life_init(&w->life);
    w->port = (slit__port){ w, g_fill, g_text, NULL, g_clip, g_measure, g_fit, g_clock, g_timer,
                            g_edit_open, g_edit_text, g_edit_close };
    w->mdc = CreateCompatibleDC(NULL);
    if (!w->mdc) { win_release(w); return SLIT_GUI_E_SYSTEM; }
    read_look(w);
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
    slit_gui_status st = win_alloc_init(d, &dn, &w);
    if (st != SLIT_GUI_OK) return st;
    w->hwnd = hwnd; w->owned_hwnd = 0;
    slit__life_attach(&w->life);
    no_ime(hwnd);
    w->dpi = dpi_of(hwnd); make_fonts(w);
    read_look(w);
    sync_surface(w, 1);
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
    hook_destroy(w);
    uia_destroy(w, w->hwnd);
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
    slit_gui_status st = win_alloc_init(d, &dn, &w);
    if (st != SLIT_GUI_OK) return st;
    w->owned_hwnd = 1;
    int cx = dn.kind == SLIT_GUI_PANEL ? CW_USEDEFAULT : 0, cy = dn.kind == SLIT_GUI_PANEL ? CW_USEDEFAULT : 0;
    int cw = dn.kind == SLIT_GUI_PANEL ? 100 : dn.kind == SLIT_GUI_CHILD ? 0 : 1;
    int ch = dn.kind == SLIT_GUI_PANEL ? 100 : dn.kind == SLIT_GUI_CHILD ? 0 : 1;
    DWORD style = kinds[dn.kind].style;
    if (dn.kind == SLIT_GUI_CHILD && (dn.flags & SLIT_GUI_HIDDEN)) style &= ~WS_VISIBLE;
    DWORD ex = kinds[dn.kind].ex;
    if (dn.kind == SLIT_GUI_POPUP && (dn.flags & SLIT_GUI_FOCUSABLE)) ex &= ~WS_EX_NOACTIVATE;
    HWND h = CreateWindowExW(ex, L"SlitGUI", d->title ? d->title : L"", style,
                             cx, cy, cw, ch, d->owner, NULL, inst, w);
    if (!h) { slit__life_detach(&w->life); win_release(w); return SLIT_GUI_E_SYSTEM; }
    if (dn.kind == SLIT_GUI_OVERLAY) SetLayeredWindowAttributes(h, 0, 235, LWA_ALPHA);
    no_ime(h);
    w->dpi = dpi_of(h); make_fonts(w);
    if (dn.kind == SLIT_GUI_PANEL) {
        read_look(w);
        RECT r = { 0, 0, slit__px(dn.width_dip, w->dpi), slit__px(dn.height_dip, w->dpi) };
        AdjustWindowRectEx(&r, style, FALSE, 0);
        SetWindowPos(h, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        sync_surface(w, 1);
        if (slit__life_alive(&w->life) && w->hwnd && !(dn.flags & SLIT_GUI_HIDDEN)) ShowWindow(h, SW_SHOW);
    } else if (dn.kind == SLIT_GUI_CHILD) {
        if (dn.width_dip > 0 && dn.height_dip > 0)
            SetWindowPos(h, NULL, 0, 0, slit__px(dn.width_dip, w->dpi), slit__px(dn.height_dip, w->dpi),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        sync_surface(w, 1);
    }
    if (!slit__life_alive(&w->life)) { win_release(w); return SLIT_GUI_E_STATE; }
    win_release(w);
    *out = w;
    return SLIT_GUI_OK;
}
