/* Native module: dark mode for a window of ordinary Win32 controls (dialogs a program already has).
 * Only exported Windows calls; the dark control styles are reached by their class names, and
 * where Windows lacks one the control stays light. The choice of colours is platform-free. No CRT. */
#ifdef _WIN32
#include "../slit_gui.h"
#endif
#include "../core/mod_api.h"

enum { SLIT__NC_EDIT = 0x0133, SLIT__NC_LIST = 0x0134, SLIT__NC_BTN = 0x0135, SLIT__NC_STATIC = 0x0138 };

/* Which look role is behind a control that asks with WM_CTLCOLOR* `msg`; -1: not such a message.
 * A read-only or disabled edit asks as a static text. */
int slit__native_back(unsigned msg, int is_edit) {
    switch (msg) {
    case SLIT__NC_EDIT: case SLIT__NC_LIST: return SLIT__C_BG2;
    case SLIT__NC_STATIC: return is_edit ? SLIT__C_BG2 : SLIT__C_BG;
    case SLIT__NC_BTN: return SLIT__C_BG;
    default: return -1;
    }
}

#ifdef _WIN32
typedef struct {
    slit_gui_native_desc d;
    slit__look look;
    int dark;
    HBRUSH back, field;
    WNDPROC next;
} native_t;
static const wchar_t k_prop[] = L"slit_gui.native";

static COLORREF cref(unsigned rgb) { return RGB(rgb >> 16 & 255u, rgb >> 8 & 255u, rgb & 255u); }
static int is_class(HWND h, const wchar_t *name) {
    wchar_t c[32];
    return GetClassNameW(h, c, 32) > 0 && lstrcmpiW(c, name) == 0;
}
static void fill_look(slit_gui_native_look *o, const slit__look *k, int dark) {
    o->dark = dark != 0;
    o->back = cref(k->c[SLIT__C_BG]); o->field = cref(k->c[SLIT__C_BG2]); o->raised = cref(k->c[SLIT__C_BG3]);
    o->text = cref(k->c[SLIT__C_FG]); o->muted = cref(k->c[SLIT__C_MUTED]); o->line = cref(k->c[SLIT__C_LINE]);
}

typedef HRESULT (WINAPI *set_theme_fn)(HWND, LPCWSTR, LPCWSTR);
typedef struct { set_theme_fn set; int dark; } each_t;
static BOOL CALLBACK each_control(HWND h, LPARAM lp) {
    const each_t *e = (const each_t *)lp;
    int combo = is_class(h, L"ComboBox");
    /* the file dialog's style has a softer edit frame, but light scroll bars */
    int line = is_class(h, L"Edit") && !(GetWindowLongW(h, GWL_STYLE) & (WS_VSCROLL | WS_HSCROLL));
    e->set(h, !e->dark ? NULL : combo || line ? L"DarkMode_CFD" : L"DarkMode_Explorer", NULL);
    COMBOBOXINFO ci = { .cbSize = sizeof ci };
    if (combo && GetComboBoxInfo(h, &ci) && ci.hwndList)          /* its list is not a child window */
        e->set(ci.hwndList, e->dark ? L"DarkMode_Explorer" : NULL, NULL);
    return TRUE;
}

/* Reads the look again; force: also when nothing changed. */
static void refresh(HWND h, native_t *t, int force) {
    slit__look k;
    int dark = slit__system_look(&k, t->d.theme, (int)t->d.palette), same = dark == t->dark;
    for (int i = 0; same && i < SLIT__C_COUNT; i++) same = k.c[i] == t->look.c[i];
    if (same && !force) return;
    int was = t->dark;
    t->look = k; t->dark = dark;
    if (t->back) DeleteObject(t->back);
    if (t->field) DeleteObject(t->field);
    t->back = CreateSolidBrush(cref(k.c[SLIT__C_BG])); t->field = CreateSolidBrush(cref(k.c[SLIT__C_BG2]));
    slit__dwm_dark(h, dark);
    if (!(t->d.flags & SLIT_GUI_NATIVE_TITLE) && (dark || was)) {
        HMODULE m = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);   /* kept: the controls use it */
        each_t e = { m ? (set_theme_fn)(void *)GetProcAddress(m, "SetWindowTheme") : NULL, dark };
        if (e.set) EnumChildWindows(h, each_control, (LPARAM)&e);
    }
    if (t->d.changed) {
        slit_gui_native_look o;
        fill_look(&o, &k, dark);
        t->d.changed(h, &o, t->d.user);
    }
    if (!(t->d.flags & SLIT_GUI_NATIVE_TITLE))
        RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

static LRESULT CALLBACK native_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    native_t *t = GetPropW(h, k_prop);
    if (!t) return DefWindowProcW(h, msg, wp, lp);
    WNDPROC next = t->next;
    if (msg == WM_NCDESTROY) {
        RemovePropW(h, k_prop);
        if ((WNDPROC)GetWindowLongPtrW(h, GWLP_WNDPROC) == native_proc) SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)next);
        if (t->back) DeleteObject(t->back);
        if (t->field) DeleteObject(t->field);
        HeapFree(GetProcessHeap(), 0, t);
        return CallWindowProcW(next, h, msg, wp, lp);
    }
    /* Leaving high contrast, the setting changes before the system's colours do: refresh on both,
     * and always when the colours changed, which `changed` may have read. */
    if (msg == WM_SETTINGCHANGE || msg == WM_SYSCOLORCHANGE) refresh(h, t, msg == WM_SYSCOLORCHANGE);
    else if (t->dark && !(t->d.flags & SLIT_GUI_NATIVE_TITLE)) {
        int role = slit__native_back(msg, msg == WM_CTLCOLORSTATIC && is_class((HWND)lp, L"Edit"));
        if (role >= 0) {
            SetTextColor((HDC)wp, cref(t->look.c[IsWindowEnabled((HWND)lp) ? SLIT__C_FG : SLIT__C_MUTED]));
            SetBkColor((HDC)wp, cref(t->look.c[role]));
            return (LRESULT)(role == SLIT__C_BG ? t->back : t->field);
        }
        RECT r;
        if (msg == WM_ERASEBKGND && GetClientRect(h, &r)) { FillRect((HDC)wp, &r, t->back); return 1; }
    }
    return CallWindowProcW(next, h, msg, wp, lp);
}

slit_gui_status slit_gui_native_attach(HWND hwnd, const slit_gui_native_desc *d) {
    static const slit_gui_native_desc none;
    if (!d) d = &none;
    if (!hwnd || !IsWindow(hwnd) || (unsigned)d->theme > SLIT_GUI_THEME_DARK ||
        (unsigned)d->palette >= SLIT__P_COUNT || (d->flags & ~(unsigned)SLIT_GUI_NATIVE_TITLE)) return SLIT_GUI_E_ARG;
    if (GetWindowThreadProcessId(hwnd, NULL) != GetCurrentThreadId()) return SLIT_GUI_E_THREAD;
    native_t *t = GetPropW(hwnd, k_prop);
    if (!t) {
        t = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *t);
        if (!t) return SLIT_GUI_E_SYSTEM;
        t->next = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
        if (!t->next || !SetPropW(hwnd, k_prop, t)) { HeapFree(GetProcessHeap(), 0, t); return SLIT_GUI_E_SYSTEM; }
        if (!SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)native_proc)) {
            RemovePropW(hwnd, k_prop); HeapFree(GetProcessHeap(), 0, t); return SLIT_GUI_E_SYSTEM;
        }
    }
    t->d = *d;
    refresh(hwnd, t, 1);
    return SLIT_GUI_OK;
}

slit_gui_status slit_gui_native_look_now(slit_gui_theme theme, slit_gui_palette palette, slit_gui_native_look *out) {
    if (!out || (unsigned)theme > SLIT_GUI_THEME_DARK || (unsigned)palette >= SLIT__P_COUNT) return SLIT_GUI_E_ARG;
    slit__look k;
    int dark = slit__system_look(&k, theme, (int)palette);
    fill_look(out, &k, dark);
    return SLIT_GUI_OK;
}
#endif
