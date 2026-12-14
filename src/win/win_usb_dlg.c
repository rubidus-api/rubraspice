/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_usb_dlg.h"
#include "win_modal.h"
#include "win_resources.h"

#include <shellapi.h>
#include <stdio.h>
#include <string.h>

enum {
    ID_USB_LIST        = 7501,
    ID_USB_BTN_REFRESH = 7502,
    ID_USB_BTN_TOGGLE  = 7503,
    ID_USB_BTN_INSTALL = 7504,
};

enum {
    RS_USB_UI_MAX_DEVS = 32u,
};

typedef struct {
    HWND              hwnd;
    rs_win_session_t *sess;
    HFONT             font;
    bool              done;

    HWND lbl_status;
    HWND lst_devs;
    HWND btn_refresh;
    HWND btn_toggle;
    HWND btn_install;
    HWND btn_close;

    rs_win_usb_dev_t devs[RS_USB_UI_MAX_DEVS];
    size_t           dev_count;
    int              slot_for_dev[RS_USB_UI_MAX_DEVS];
} rs_usb_dlg_ui_t;

static const wchar_t *rs_usb_class_label(uint8_t cls) {
    switch (cls) {
    case 0x00u: return L"Composite";
    case 0x01u: return L"Audio";
    case 0x02u: return L"CDC";
    case 0x03u: return L"HID";
    case 0x06u: return L"Image";
    case 0x07u: return L"Printer";
    case 0x08u: return L"Storage";
    case 0x0au: return L"CDC-Data";
    case 0x0bu: return L"SmartCard";
    case 0x0eu: return L"Video";
    case 0xe0u: return L"Wireless";
    case 0xffu: return L"Vendor";
    default:    return L"USB";
    }
}

static bool rs_usb_dev_same(const rs_win_usb_dev_t *a, const rs_win_usb_dev_t *b) {
    return a->vid == b->vid && a->pid == b->pid &&
           wcscmp(a->instance_id, b->instance_id) == 0;
}

static void rs_usb_refresh_list(rs_usb_dlg_ui_t *ui) {
    if (ui == nullptr || ui->lst_devs == nullptr) return;
    LRESULT prev_sel = SendMessageW(ui->lst_devs, LB_GETCURSEL, 0, 0);
    SendMessageW(ui->lst_devs, LB_RESETCONTENT, 0, 0);

    bool avail = rs_win_usbdk_available();
    uint32_t slots = rs_win_session_get_usb_slot_count(ui->sess);
    wchar_t st_msg[256];
    if (!avail) {
        _snwprintf(st_msg, 256u,
                   L"UsbDk driver/DLL (UsbDkHelper.dll) not installed on this PC. (%u SPICE USB slots)",
                   (unsigned)slots);
        ui->dev_count = 0u;
    } else {
        size_t cnt = 0u;
        (void)rs_win_usbdk_enumerate(ui->devs, RS_USB_UI_MAX_DEVS, &cnt);
        ui->dev_count = cnt;
        _snwprintf(st_msg, 256u,
                   L"UsbDk ready   |   SPICE USBRedir slots: %u   |   Host devices: %zu",
                   (unsigned)slots, cnt);

        for (size_t i = 0u; i < cnt; ++i) {
            ui->slot_for_dev[i] = -1;
            for (uint32_t s = 0u; s < RS_WIN_MAX_USB_SLOTS; ++s) {
                bool att = false;
                rs_win_usb_dev_t sdev = { 0 };
                if (rs_win_session_get_usb_slot_device(ui->sess, s, &att, &sdev) &&
                    att && rs_usb_dev_same(&ui->devs[i], &sdev)) {
                    ui->slot_for_dev[i] = (int)s;
                    break;
                }
            }
            wchar_t row[256];
            wchar_t tag[32];
            if (ui->slot_for_dev[i] >= 0) {
                _snwprintf(tag, 32u, L"[Attached #%d]", ui->slot_for_dev[i] + 1);
            } else {
                _snwprintf(tag, 32u, L"[Local]");
            }
            tag[31] = L'\0';
            _snwprintf(row, 256u, L"%-14ls %04x:%04x  %-10ls  port=%llu  %ls",
                       tag,
                       (unsigned)ui->devs[i].vid, (unsigned)ui->devs[i].pid,
                       rs_usb_class_label(ui->devs[i].dev_class),
                       (unsigned long long)ui->devs[i].port,
                       ui->devs[i].instance_id);
            row[255] = L'\0';
            SendMessageW(ui->lst_devs, LB_ADDSTRING, 0, (LPARAM)row);
        }
        if (cnt > 0u) {
            LRESULT sel = (prev_sel >= 0 && (size_t)prev_sel < cnt) ? prev_sel : 0;
            SendMessageW(ui->lst_devs, LB_SETCURSEL, (WPARAM)sel, 0);
        }
    }
    st_msg[255] = L'\0';
    SetWindowTextW(ui->lbl_status, st_msg);
    EnableWindow(ui->btn_toggle, (avail && slots > 0u && ui->dev_count > 0u) ? TRUE : FALSE);
    if (ui->btn_install != nullptr) {
        ShowWindow(ui->btn_install, avail ? SW_HIDE : SW_SHOW);
        EnableWindow(ui->btn_install, avail ? FALSE : TRUE);
    }
}

static void rs_usb_install_usbdk(rs_usb_dlg_ui_t *ui) {
    if (ui == nullptr || ui->hwnd == nullptr) return;
    int ans = MessageBoxW(
        ui->hwnd,
        L"Open a terminal window running:\r\n"
        L"  winget install -e --id daynix.UsbDk\r\n\r\n"
        L"You can review the license/package terms in the console and approve the UAC prompt.\r\n"
        L"Click Refresh in this dialog once installation finishes.",
        L"Install UsbDk Driver",
        MB_YESNO | MB_ICONQUESTION);
    if (ans != IDYES) return;

    if (SearchPathW(nullptr, L"winget.exe", nullptr, 0u, nullptr, nullptr) == 0u) {
        MessageBoxW(
            ui->hwnd,
            L"winget.exe was not found on this Windows system.\r\n\r\n"
            L"Opening the official UsbDk releases page so you can download UsbDk_*_x64.msi manually.",
            L"Install UsbDk Driver",
            MB_OK | MB_ICONINFORMATION);
        (void)ShellExecuteW(
            ui->hwnd, L"open", L"https://github.com/daynix/UsbDk/releases/latest",
            nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }

    HINSTANCE sh_res = ShellExecuteW(
        ui->hwnd,
        L"open",
        L"cmd.exe",
        L"/k winget install -e --id daynix.UsbDk",
        nullptr,
        SW_SHOWNORMAL);
    if ((INT_PTR)sh_res <= 32) {
        MessageBoxW(
            ui->hwnd,
            L"Could not open terminal for winget.\r\n\r\n"
            L"Opening the official UsbDk releases page instead.",
            L"Install UsbDk Driver",
            MB_OK | MB_ICONWARNING);
        (void)ShellExecuteW(
            ui->hwnd, L"open", L"https://github.com/daynix/UsbDk/releases/latest",
            nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }

    SetWindowTextW(
        ui->lbl_status,
        L"Terminal opened for 'winget install -e --id daynix.UsbDk'. Click Refresh after install.");
}

static void rs_usb_apply_layout(rs_usb_dlg_ui_t *ui, int dpi) {
    if (ui == nullptr) return;
    HFONT new_font = rs_win_create_ui_font_pt(dpi, 10, false);
    HFONT f = (new_font != nullptr) ? new_font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    const struct { HWND h; int x; int y; int w; int hgt; } items[] = {
        { ui->lbl_status,   16,  14, 488,  22 },
        { ui->lst_devs,     16,  44, 488, 252 },
        { ui->btn_refresh,  16, 310,  92,  32 },
        { ui->btn_toggle,  114, 310, 134,  32 },
        { ui->btn_install, 254, 310, 140,  32 },
        { ui->btn_close,   410, 310,  94,  32 },
    };
    for (size_t i = 0u; i < sizeof(items) / sizeof(items[0]); ++i) {
        if (items[i].h != nullptr) {
            MoveWindow(items[i].h,
                rs_win_scale_px(items[i].x, dpi),
                rs_win_scale_px(items[i].y, dpi),
                rs_win_scale_px(items[i].w, dpi),
                rs_win_scale_px(items[i].hgt, dpi),
                TRUE);
            SendMessageW(items[i].h, WM_SETFONT, (WPARAM)f, TRUE);
        }
    }
    if (ui->font != nullptr) DeleteObject(ui->font);
    ui->font = new_font;
}

static LRESULT CALLBACK rs_usb_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    rs_usb_dlg_ui_t *ui = (rs_usb_dlg_ui_t *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        ui = (rs_usb_dlg_ui_t *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ui);
        return 0;
    }
    case WM_COMMAND:
        if (ui == nullptr) break;
        if (LOWORD(wp) == ID_USB_BTN_REFRESH) {
            rs_usb_refresh_list(ui);
            return 0;
        }
        if (LOWORD(wp) == ID_USB_BTN_INSTALL) {
            rs_usb_install_usbdk(ui);
            return 0;
        }
        if (LOWORD(wp) == ID_USB_BTN_TOGGLE ||
            (LOWORD(wp) == ID_USB_LIST && HIWORD(wp) == LBN_DBLCLK)) {
            LRESULT sel = SendMessageW(ui->lst_devs, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && (size_t)sel < ui->dev_count) {
                int sidx = ui->slot_for_dev[(size_t)sel];
                if (sidx >= 0) {
                    (void)rs_win_session_usb_detach(ui->sess, (uint32_t)sidx);
                } else {
                    int free_slot = -1;
                    for (uint32_t s = 0u; s < RS_WIN_MAX_USB_SLOTS; ++s) {
                        bool att = false;
                        if (rs_win_session_get_usb_slot_device(ui->sess, s, &att, nullptr) && !att) {
                            free_slot = (int)s;
                            break;
                        }
                    }
                    if (free_slot >= 0) {
                        (void)rs_win_session_usb_attach(
                            ui->sess, (uint32_t)free_slot, &ui->devs[(size_t)sel]);
                    } else {
                        MessageBoxW(hwnd, L"All SPICE USB redirection slots are busy.",
                                    L"RubraSpice USB", MB_OK | MB_ICONINFORMATION);
                    }
                }
                Sleep(60u);
                rs_usb_refresh_list(ui);
            }
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL || LOWORD(wp) == IDOK) {
            ui->done = true;
            return 0;
        }
        break;

    case WM_DPICHANGED:
        if (ui != nullptr) {
            int new_dpi = HIWORD(wp);
            const RECT *r = (const RECT *)lp;
            if (r != nullptr) {
                SetWindowPos(
                    hwnd, nullptr,
                    r->left, r->top,
                    r->right - r->left, r->bottom - r->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            rs_usb_apply_layout(ui, new_dpi);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;

    case WM_CLOSE:
    case WM_DESTROY:
        if (ui != nullptr) ui->done = true;
        return 0;

    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void rs_win_usb_dialog(
    HINSTANCE hinst,
    HWND owner,
    rs_win_session_t *sess) {
    if (hinst == nullptr) hinst = GetModuleHandleW(nullptr);

    static bool cls_reg = false;
    static const wchar_t k_cls[] = L"RubraSpiceUsbDlg";
    if (!cls_reg) {
        WNDCLASSW wc = {
            .lpfnWndProc = rs_usb_dlg_proc,
            .hInstance = hinst,
            .hCursor = LoadCursorW(nullptr, IDC_ARROW),
            .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
            .lpszClassName = k_cls,
        };
        if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        cls_reg = true;
    }

    rs_usb_dlg_ui_t ui = { .sess = sess };
    static const DWORD k_style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    static const DWORD k_ex_style = WS_EX_DLGMODALFRAME;
    int odpi = rs_win_get_dpi(owner != nullptr ? owner : GetDesktopWindow());
    int w = 0, h = 0;
    rs_win_adjust_window_size(
        rs_win_scale_px(520, odpi), rs_win_scale_px(358, odpi),
        k_style, k_ex_style, odpi, &w, &h);
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    RECT or = { 0 };
    if (owner != nullptr && GetWindowRect(owner, &or)) {
        x = or.left + ((or.right - or.left) - w) / 2;
        y = or.top + ((or.bottom - or.top) - h) / 2;
    }

    HWND dlg = CreateWindowExW(
        k_ex_style, k_cls, L"RubraSpice \u2014 USB Redirection (UsbDk)",
        k_style, x, y, w, h, owner, nullptr, hinst, &ui);
    if (dlg == nullptr) return;
    ui.hwnd = dlg;
    rs_win_apply_window_icon(dlg, hinst);

    int dpi = rs_win_get_dpi(dlg);
    if (dpi != odpi) {
        rs_win_adjust_window_size(
            rs_win_scale_px(520, dpi), rs_win_scale_px(358, dpi),
            k_style, k_ex_style, dpi, &w, &h);
        SetWindowPos(dlg, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    ui.lbl_status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, dlg, nullptr, hinst, nullptr);
    ui.lst_devs = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_USB_LIST, hinst, nullptr);
    ui.btn_refresh = CreateWindowExW(0, L"BUTTON", L"Refresh",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_USB_BTN_REFRESH, hinst, nullptr);
    ui.btn_toggle = CreateWindowExW(0, L"BUTTON", L"Attach / Detach",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_USB_BTN_TOGGLE, hinst, nullptr);
    ui.btn_install = CreateWindowExW(0, L"BUTTON", L"Install UsbDk...",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)ID_USB_BTN_INSTALL, hinst, nullptr);
    ui.btn_close = CreateWindowExW(0, L"BUTTON", L"Close",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, dlg, (HMENU)(INT_PTR)IDCANCEL, hinst, nullptr);

    rs_usb_apply_layout(&ui, dpi);
    rs_usb_refresh_list(&ui);
    rs_win_modal_run(dlg, owner, &ui.done);
    if (ui.font != nullptr) {
        DeleteObject(ui.font);
        ui.font = nullptr;
    }
}

#endif /* _WIN32 */
