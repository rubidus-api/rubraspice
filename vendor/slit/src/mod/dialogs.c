/* M3 dialogs module (RFC-0001 L4): modal questions built on the public API, in place of MessageBoxW.
 * One PANEL with an owner and its own message loop. Linked only by executables that call it. No CRT. */
#ifdef _WIN32
#include "../slit_gui.h"
#endif
#include "../core/mod_api.h"

/* The line of s[0..len) that starts at from: returns its length and sets *next to the line after. */
int slit__dialog_line(const wchar_t *s, int from, int len, int *next) {
    int i = from;
    while (i < len && s[i] != L'\n') i++;
    *next = i < len ? i + 1 : len;
    return (i > from && s[i - 1] == L'\r' ? i - 1 : i) - from;
}
/* The button of Esc and the close button. Never def: a program that leaves cancel 0 must not have Esc delete. */
int slit__dialog_cancel(int count, int def, int cancel) {
    return count == 1 ? 0 : cancel >= 0 && cancel < count && cancel != def ? cancel : -1;
}
slit__rect slit__dialog_place(slit__rect over, int w, int h, slit__rect work) {
    int x = over.l + ((over.r - over.l) - w) / 2, y = over.t + ((over.b - over.t) - h) / 2;
    if (x > work.r - w) x = work.r - w;
    if (y > work.b - h) y = work.b - h;
    if (x < work.l) x = work.l;
    if (y < work.t) y = work.t;
    return (slit__rect){ x, y, x + w, y + h };
}
typedef struct { wchar_t *o; int cap, n; } dout;
static void dadd(dout *d, const wchar_t *s, int n) {
    for (int i = 0; n < 0 ? s[i] != 0 : i < n; i++) { if (d->n < d->cap - 1) d->o[d->n] = s[i]; d->n++; }
}
/* Title, text and buttons for the clipboard; returns the length needed without the ending 0. */
int slit__dialog_copy(const wchar_t *title, const wchar_t *text, int len,
                      const wchar_t *const *buttons, int count, wchar_t *out, int cap) {
    dout d = { out, cap, 0 };
    dadd(&d, title, -1); dadd(&d, L"\r\n\r\n", 4);
    for (int at = 0, nx; at < len; at = nx) {
        int n = slit__dialog_line(text, at, len, &nx);
        dadd(&d, text + at, n); dadd(&d, L"\r\n", 2);
    }
    dadd(&d, L"\r\n", 2);
    for (int k = 0; k < count; k++) {
        if (k) dadd(&d, L"   ", 3);
        for (const wchar_t *s = buttons[k]; *s; s++) {
            wchar_t x = s[1];                    /* the access key's mark goes; "&&" is one & */
            if (*s == L'&' && (x == L'&' || (x >= L'0' && x <= L'9') || (x >= L'A' && x <= L'Z') || (x >= L'a' && x <= L'z'))) s++;
            dadd(&d, s, 1);
        }
    }
    dadd(&d, L"\r\n", 2);
    if (cap > 0) out[d.n < cap ? d.n : cap - 1] = 0;
    return d.n;
}

#ifdef _WIN32
enum { TEXT_MAX = 16384, EDIT_ID = 100 };
typedef struct {
    const slit_gui_dialog *d;
    const wchar_t *text, *title, *const *buttons;
    int len, count, def, cancel, width;
    wchar_t *edit; int cap; unsigned edit_flags;
    slit_gui_win *w;                    /* 0 once it is gone */
    HWND owner;                         /* the window to enable again, or 0 */
    int done, result;
} dlg;

static void finish(dlg *c, int result) { if (!c->done) { c->done = 1; c->result = result; } }
/* Before the dialog goes, so that Windows gives the focus back to the owner. */
static void free_owner(dlg *c) { if (c->owner) EnableWindow(c->owner, TRUE); c->owner = NULL; }

static void dlg_describe(slit_gui_win *w, void *u) {
    dlg *c = u;
    for (int at = 0, nx; at < c->len; at = nx) {
        int n = slit__dialog_line(c->text, at, c->len, &nx);
        if (n > 0) slit_gui_put(w, &(slit_gui_box){ .text = c->text + at, .len = n, .style = at ? SLIT_GUI_NORMAL : c->d->style });
        slit_gui_break(w);
    }
    if (c->edit) {
        slit_gui_put(w, &(slit_gui_box){ .id = EDIT_ID, .behaviour = SLIT_GUI_B_EDIT, .buf = c->edit, .cap = c->cap,
                                         .flags = c->edit_flags | SLIT_GUI_EDIT_INLINE, .width = c->width - 32 });
        slit_gui_break(w);
    }
    slit_gui_break(w); slit_gui_fill(w);
    for (int k = 0; k < c->count; k++)
        slit_gui_button(w, k + 1, c->buttons[k], (k == c->def ? SLIT_GUI_DEFAULT : 0u) | (k == c->cancel ? SLIT_GUI_CANCEL : 0u));
}
static bool dlg_event(slit_gui_win *w, const slit_gui_event *e, void *u) {
    (void)w;
    if (e->kind == SLIT_GUI_B_PRESS) finish(u, e->id - 1);
    return false;
}
static void dlg_close(slit_gui_win *w, void *u) {
    dlg *c = u; (void)w;
    c->w = NULL; free_owner(c); finish(c, c->cancel);
}

static void dlg_copy(const dlg *c, HWND h) {
    int n = slit__dialog_copy(c->title, c->text, c->len, c->buttons, c->count, NULL, 0);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)n + 1) * sizeof(wchar_t));
    wchar_t *p = g ? GlobalLock(g) : NULL;
    if (p) {
        slit__dialog_copy(c->title, c->text, c->len, c->buttons, c->count, p, n + 1);
        GlobalUnlock(g);
        if (OpenClipboard(h)) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, g)) g = NULL;   /* Windows owns it now */
            CloseClipboard();
        }
    }
    if (g) GlobalFree(g);
}

/* As high as its lines, over the owner, inside its monitor's work area. */
static void dlg_size(dlg *c, HWND h, HWND over) {
    MONITORINFO mi = { .cbSize = sizeof mi };
    GetMonitorInfoW(MonitorFromWindow(over ? over : GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &mi);
    RECT o = mi.rcWork;
    if (over && !IsIconic(over)) GetWindowRect(over, &o);
    slit__rect at = { o.left, o.top, o.right, o.bottom };
    slit__rect work = { mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom };
    SetWindowPos(h, NULL, work.l, work.t, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);   /* takes that monitor's DPI */
    for (int k = 0; k < 4; k++) {                /* without a scroll bar the lines may get fewer */
        const slit__panel *p = c->w ? slit__win_panel(c->w) : NULL;
        RECT wr, cr;
        if (!p) return;
        GetWindowRect(h, &wr); GetClientRect(h, &cr);
        int fw = (wr.right - wr.left) - cr.right, fh = (wr.bottom - wr.top) - cr.bottom;
        int cw = slit_gui_px(c->w, c->width), ch = p->lines * p->m.line_h + 2 * p->pad_y;
        if (cw > work.r - work.l - fw) cw = work.r - work.l - fw;
        if (ch > work.b - work.t - fh) ch = work.b - work.t - fh;
        slit__rect r = slit__dialog_place(at, cw + fw, ch + fh, work);
        SetWindowPos(h, NULL, r.l, r.t, r.r - r.l, r.b - r.t, SWP_NOZORDER | SWP_NOACTIVATE);
        if (cw == cr.right && ch == cr.bottom) return;
    }
}

/* A letter the program marked with & answers at once, with or without Alt, as in a message box.
 * Not the numbers the panel gives the other buttons: a digit typed as the dialog opens is no answer. */
static int dlg_letter(dlg *c, const MSG *m) {
    const slit__panel *p = c->w ? slit__win_panel(c->w) : NULL;
    WPARAM k = m->wParam;
    if (!p || p->editing >= 0 || k < '0' || k > 'Z' || GetKeyState(VK_CONTROL) < 0 || (m->lParam & (1L << 30))) return 0;
    for (int i = 0; i < p->n; i++)
        if (p->box[i].behaviour == SLIT__B_PRESS && p->items[i].key_explicit == 1 && (CharUpperW((LPWSTR)(UINT_PTR)p->items[i].key) == (LPWSTR)(UINT_PTR)k)) {
            finish(c, p->box[i].id - 1); return 1;
        }
    return 0;
}

static void dlg_loop(dlg *c, HWND h) {
    MSG m;
    while (!c->done) {
        int got = GetMessageW(&m, NULL, 0, 0);
        if (got <= 0) { if (!got) PostQuitMessage((int)m.wParam); finish(c, -1); return; }
        int ours = m.hwnd == h, in_edit = !ours && IsChild(h, m.hwnd);
        if (c->cancel < 0 && (ours || in_edit) &&          /* the grayed close box alone does not stop Alt+F4 */
            (m.message == WM_CLOSE || (m.message == WM_SYSCOMMAND && (m.wParam & 0xFFF0) == SC_CLOSE) ||
             (m.message == WM_SYSKEYDOWN && m.wParam == VK_F4))) continue;
        if (ours && (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN) && dlg_letter(c, &m)) continue;
        if ((ours || in_edit) && m.message == WM_KEYDOWN) {
            int enter = m.wParam == VK_RETURN, esc = m.wParam == VK_ESCAPE;
            /* The key that opened the dialog, still held, must not answer it. */
            if ((enter || esc || (ours && m.wParam == VK_SPACE)) && (m.lParam & (1L << 30))) continue;
            if (ours && m.wParam == 'C' && GetKeyState(VK_CONTROL) < 0) { dlg_copy(c, h); continue; }
            if (in_edit && (enter || esc)) {     /* the box closes first; an IME may keep it open */
                TranslateMessage(&m); DispatchMessageW(&m);
                const slit__panel *p = c->w ? slit__win_panel(c->w) : NULL;
                if (p && p->editing < 0 && (enter || c->cancel >= 0)) finish(c, enter ? c->def : c->cancel);
                continue;
            }
        }
        TranslateMessage(&m); DispatchMessageW(&m);
    }
}

static int dlg_run(HWND owner, const slit_gui_dialog *d, wchar_t *edit, int cap, unsigned edit_flags) {
    static const wchar_t *const ok[] = { L"OK" };
    if (!d || d->count < 0 || d->count > 4 || (d->count && !d->buttons) || d->width_dip < 0) return -1;
    dlg c = { .d = d, .title = d->title ? d->title : L"", .text = d->text ? d->text : L"",
              .buttons = d->count ? d->buttons : ok, .count = d->count ? d->count : 1,
              .width = d->width_dip ? d->width_dip : 360, .edit = edit, .cap = cap, .edit_flags = edit_flags, .result = -1 };
    c.def = d->def > 0 && d->def < c.count ? d->def : 0;
    c.cancel = slit__dialog_cancel(c.count, c.def, d->cancel);
    int lines = 1, units = 64;
    while (c.len < TEXT_MAX && c.text[c.len]) lines += c.text[c.len++] == L'\n';
    for (int k = 0; k < c.count; k++) {
        if (!c.buttons[k]) return -1;
        for (const wchar_t *s = c.buttons[k]; *s; s++) units++;
    }
    HWND over = owner && IsWindow(owner) ? GetAncestor(owner, GA_ROOT) : NULL;
    slit_gui_desc sd = {
        .kind = SLIT_GUI_PANEL, .title = c.title, .describe = dlg_describe, .on_event = dlg_event, .on_close = dlg_close,
        .user = &c, .owner = over, .flags = SLIT_GUI_HIDDEN, .width_dip = c.width, .multi_lines = 1,   /* no edit line */
        .max_boxes = 2 * lines + 16 + c.len / 8, .text_units = c.len + units, .palette = d->palette };
    if (slit_gui_create(&sd, &c.w) != SLIT_GUI_OK) return -1;
    HWND h = slit_gui_hwnd(c.w);
    slit_gui_set_theme(c.w, d->theme);
    SetWindowLongW(h, GWL_STYLE, (LONG)(WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN));
    SetWindowLongW(h, GWL_EXSTYLE, GetWindowLongW(h, GWL_EXSTYLE) | WS_EX_DLGMODALFRAME);
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (c.cancel < 0) EnableMenuItem(GetSystemMenu(h, FALSE), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED);
    dlg_size(&c, h, over);
    slit__panel *p = c.w ? slit__win_panel(c.w) : NULL;
    for (int i = 0; p && !edit && i < p->n; i++)
        if (p->box[i].id == c.def + 1) { p->focus = i; p->fid = c.def + 1; p->findex = 0; }
    if (over && IsWindowEnabled(over)) { c.owner = over; EnableWindow(over, FALSE); }
    if (d->style == SLIT_GUI_ERROR || d->style == SLIT_GUI_WARN)
        MessageBeep(d->style == SLIT_GUI_ERROR ? MB_ICONERROR : MB_ICONWARNING);
    if (c.w) slit_gui_show(c.w);
    HWND box = GetFocus();
    if (edit && c.w && box && IsChild(h, box)) SendMessageW(box, EM_SETSEL, 0, -1);
    dlg_loop(&c, h);
    free_owner(&c);
    if (c.w) DestroyWindow(h);
    return over && !IsWindow(over) ? -1 : c.result;
}

int slit_gui_ask(HWND owner, const slit_gui_dialog *d) { return dlg_run(owner, d, NULL, 0, 0); }

bool slit_gui_ask_text(HWND owner, const slit_gui_dialog *d, wchar_t *buf, int cap, unsigned edit_flags) {
    if (!d || !buf || cap < 1 || cap > TEXT_MAX || (edit_flags & ~(unsigned)SLIT_GUI_EDIT_MASKED)) return false;
    wchar_t *tmp = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)cap * sizeof *tmp);
    if (!tmp) return false;
    for (int i = 0; i < cap - 1 && buf[i]; i++) tmp[i] = buf[i];
    int def = d->def > 0 && d->def < d->count ? d->def : 0;
    bool yes = dlg_run(owner, d, tmp, cap, edit_flags) == def;
    if (yes) for (int i = 0; i < cap; i++) buf[i] = tmp[i];
    for (int i = 0; i < cap; i++) ((volatile wchar_t *)tmp)[i] = 0;   /* it may be a password */
    HeapFree(GetProcessHeap(), 0, tmp);
    return yes;
}
#endif
