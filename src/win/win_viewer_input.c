/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <imm.h>
#include <stdlib.h>
#include <string.h>

static rs_viewer_win_t *g_hook_viewer = nullptr;

static LRESULT CALLBACK rs_ll_kbd_proc(int code, WPARAM wp, LPARAM lp) {
    rs_viewer_win_t *vw = g_hook_viewer;
    if (code == HC_ACTION && vw != nullptr && !vw->disconnecting &&
        (vw->captured || vw->fullscreen) &&
        GetForegroundWindow() == vw->hwnd) {
        const KBDLLHOOKSTRUCT *kb = (const KBDLLHOOKSTRUCT *)lp;
        if (kb != nullptr && (kb->flags & LLKHF_INJECTED) == 0u) {
            bool is_down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
            bool is_up = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
            if (is_down || is_up) {
                switch (kb->vkCode) {
                case VK_LCONTROL: vw->hook_lctrl = is_down; break;
                case VK_RCONTROL: vw->hook_rctrl = is_down; break;
                case VK_LMENU:    vw->hook_lalt = is_down; break;
                case VK_RMENU:    vw->hook_ralt = is_down; break;
                default: break;
                }
                bool ctrl = vw->hook_lctrl || vw->hook_rctrl;
                bool alt = vw->hook_lalt || vw->hook_ralt;
                if (is_down && ctrl && alt) {
                    if (kb->vkCode == VK_F12) {
                        vw->suppressed_hotkey_vk = VK_F12;
                        PostMessageW(vw->hwnd, WM_APP_TOGGLE_CAPTURE, 0, 0);
                        return 1;
                    }
                    if (kb->vkCode == VK_RETURN) {
                        vw->suppressed_hotkey_vk = VK_RETURN;
                        PostMessageW(vw->hwnd, WM_APP_TOGGLE_FULLSCREEN, 0, 0);
                        return 1;
                    }
                    if (kb->vkCode == VK_END || kb->vkCode == VK_INSERT) {
                        vw->suppressed_hotkey_vk = (uint32_t)kb->vkCode;
                        PostMessageW(vw->hwnd, WM_APP_SEND_CAD, 0, 0);
                        return 1;
                    }
                }
                if (is_up && vw->suppressed_hotkey_vk != 0u &&
                    kb->vkCode == vw->suppressed_hotkey_vk) {
                    vw->suppressed_hotkey_vk = 0u;
                    return 1;
                }
                if (vw->sess != nullptr) {
                    uint32_t sc = rs_win_llhook_to_xt_scancode(
                        (uint32_t)kb->vkCode,
                        (uint32_t)kb->scanCode,
                        (kb->flags & LLKHF_EXTENDED) != 0u);
                    if (sc != 0u) {
                        rs_win_input_cmd_t cmd = {
                            .kind = is_down ? RS_INP_CMD_KEY_DOWN : RS_INP_CMD_KEY_UP,
                            .u1 = sc,
                        };
                        rs_win_session_enqueue_input(vw->sess, &cmd);
                    }
                }
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

/* Keeps the host's input method out of a viewer window: keys typed there belong to the guest,
 * whose own input method handles them. Without this a host input method takes the Hangul key and
 * right Alt for itself (switching the host's layout) and the viewer never sees them unless input is
 * captured. imm32 is loaded at run time so the import list stays as THIRD_PARTY_NOTICES.md gives it. */
void rs_viewer_detach_host_ime(HWND hwnd) {
    if (hwnd == nullptr) return;
    typedef BOOL (WINAPI *rs_imm_assoc_ex_fn)(HWND, HIMC, DWORD);
    static rs_imm_assoc_ex_fn fn = nullptr;
    static bool looked = false;
    if (!looked) {
        looked = true;
        HMODULE imm = LoadLibraryExW(L"imm32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC fp = (imm != nullptr) ? GetProcAddress(imm, "ImmAssociateContextEx") : nullptr;
        if (fp != nullptr) memcpy(&fn, &fp, sizeof(fn));
    }
    if (fn != nullptr) (void)fn(hwnd, nullptr, IACE_CHILDREN);
}

void rs_viewer_clear_kbd_hook(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    if (vw->kbd_hook != nullptr) {
        UnhookWindowsHookEx(vw->kbd_hook);
        vw->kbd_hook = nullptr;
    }
    vw->hook_lctrl = false;
    vw->hook_rctrl = false;
    vw->hook_lalt = false;
    vw->hook_ralt = false;
    vw->suppressed_hotkey_vk = 0u;
    if (g_hook_viewer == vw) g_hook_viewer = nullptr;
}

void rs_viewer_sync_kbd_hook(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    bool want = !vw->disconnecting && vw->hwnd != nullptr &&
                (vw->captured || vw->fullscreen) &&
                GetForegroundWindow() == vw->hwnd;
    if (want && vw->kbd_hook == nullptr) {
        vw->hook_lctrl = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
        vw->hook_rctrl = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
        vw->hook_lalt = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
        vw->hook_ralt = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
        vw->suppressed_hotkey_vk = 0u;
        g_hook_viewer = vw;
        vw->kbd_hook = SetWindowsHookExW(WH_KEYBOARD_LL, rs_ll_kbd_proc, vw->app->hinst, 0u);
        if (vw->kbd_hook == nullptr) {
            g_hook_viewer = nullptr;
        }
    } else if (!want && vw->kbd_hook != nullptr) {
        rs_viewer_clear_kbd_hook(vw);
    }
}

void rs_viewer_send_ctrl_alt_del(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr) return;
    rs_viewer_send_release_all(vw);
    rs_win_input_cmd_t cad = { .kind = RS_INP_CMD_CTRL_ALT_DEL };
    rs_win_session_enqueue_input(vw->sess, &cad);
}

static void rs_viewer_set_raw_mouse(rs_viewer_win_t *vw, bool enable) {
    if (vw == nullptr) return;
    if (enable) {
        if (!vw->raw_mouse_registered && vw->hwnd != nullptr) {
            RAWINPUTDEVICE rid = {
                .usUsagePage = 0x01u,
                .usUsage = 0x02u,
                .dwFlags = 0u,
                .hwndTarget = vw->hwnd,
            };
            if (RegisterRawInputDevices(&rid, 1u, sizeof(rid))) {
                vw->raw_mouse_registered = true;
            }
        }
    } else if (vw->raw_mouse_registered) {
        RAWINPUTDEVICE rid = {
            .usUsagePage = 0x01u,
            .usUsage = 0x02u,
            .dwFlags = RIDEV_REMOVE,
            .hwndTarget = nullptr,
        };
        (void)RegisterRawInputDevices(&rid, 1u, sizeof(rid));
        vw->raw_mouse_registered = false;
    }
}

void rs_viewer_sync_mouse_capture(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    bool active = !vw->disconnecting && vw->hwnd != nullptr &&
                  vw->modal_depth == 0 && GetForegroundWindow() == vw->hwnd;
    bool minimized = (vw->hwnd == nullptr) || (IsIconic(vw->hwnd) != FALSE);
    uint32_t mouse_mode = (vw->sess != nullptr) ? rs_win_session_get_mouse_mode(vw->sess) : 0u;
    bool want_clip = rs_inputs_should_clip_cursor(vw->captured, mouse_mode, active, minimized);

    RECT sr = { 0 };
    bool have_rect = false;
    if (want_clip) {
        RECT cr = { 0 };
        if (GetClientRect(vw->hwnd, &cr) && cr.right > cr.left && cr.bottom > cr.top) {
            POINT tl = { cr.left, cr.top };
            POINT br = { cr.right, cr.bottom };
            ClientToScreen(vw->hwnd, &tl);
            ClientToScreen(vw->hwnd, &br);
            sr = (RECT){ tl.x, tl.y, br.x, br.y };
            have_rect = true;
        }
    }

    if (want_clip && have_rect) {
        ClipCursor(&sr);
        vw->cursor_clipped = true;
        rs_viewer_set_raw_mouse(vw, true);
    } else {
        if (vw->cursor_clipped) {
            ClipCursor(nullptr);
            vw->cursor_clipped = false;
        }
        rs_viewer_set_raw_mouse(vw, false);
    }
}

void rs_viewer_release_capture(rs_viewer_win_t *vw) {
    if (vw == nullptr) return;
    bool was_captured = vw->captured;
    vw->captured = false;
    vw->have_last_pt = false;
    rs_viewer_sync_mouse_capture(vw);
    if (GetCapture() == vw->hwnd) ReleaseCapture();
    if (was_captured) {
        if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
    }
    rs_viewer_sync_kbd_hook(vw);
    rs_viewer_send_release_all(vw);
}

void rs_viewer_update_capture(rs_viewer_win_t *vw, bool enable) {
    if (vw == nullptr) return;
    if (enable) {
        vw->captured = true;
        vw->have_last_pt = false;
        SetFocus(vw->hwnd);
        rs_viewer_sync_mouse_capture(vw);
    } else if (vw->captured || vw->cursor_clipped || vw->raw_mouse_registered) {
        rs_viewer_release_capture(vw);
    }
    rs_viewer_sync_kbd_hook(vw);
    if (vw->tb_slit != nullptr) (void)slit_gui_invalidate(vw->tb_slit);
}

static uint8_t rs_vk_to_mouse_button(UINT msg, WPARAM wp) {
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: return RS_SPICE_MOUSE_BUTTON_LEFT;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: return RS_SPICE_MOUSE_BUTTON_MIDDLE;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP: return RS_SPICE_MOUSE_BUTTON_RIGHT;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        return (HIWORD(wp) == XBUTTON1) ? RS_SPICE_MOUSE_BUTTON_SIDE : RS_SPICE_MOUSE_BUTTON_EXTRA;
    default:
        return RS_SPICE_MOUSE_BUTTON_INVALID;
    }
}

void rs_viewer_send_button(rs_viewer_win_t *vw, HWND hwnd, UINT msg, WPARAM wp) {
    uint8_t btn = rs_vk_to_mouse_button(msg, wp);
    if (btn == RS_SPICE_MOUSE_BUTTON_INVALID) return;
    bool down = msg == WM_LBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_XBUTTONDOWN;
    bool any = (LOWORD(wp) & (MK_LBUTTON | MK_MBUTTON | MK_RBUTTON | MK_XBUTTON1 | MK_XBUTTON2)) != 0;
    if (down) SetCapture(hwnd);
    else if (!any && GetCapture() == hwnd) ReleaseCapture();
    if (vw->sess == nullptr) return;
    rs_win_input_cmd_t cmd = { .kind = down ? RS_INP_CMD_MOUSE_PRESS : RS_INP_CMD_MOUSE_RELEASE, .u8 = btn };
    rs_win_session_enqueue_input(vw->sess, &cmd);
}

void rs_viewer_send_wheel(rs_viewer_win_t *vw, int *rest, WPARAM wp) {
    int steps = rs_wheel_steps(rest, GET_WHEEL_DELTA_WPARAM(wp));
    if (vw->sess == nullptr) return;
    uint8_t btn = (steps > 0) ? RS_SPICE_MOUSE_BUTTON_UP : RS_SPICE_MOUSE_BUTTON_DOWN;
    for (int n = abs(steps); n > 0; --n) {
        rs_win_input_cmd_t pcmd = { .kind = RS_INP_CMD_MOUSE_PRESS, .u8 = btn };
        rs_win_input_cmd_t rcmd = { .kind = RS_INP_CMD_MOUSE_RELEASE, .u8 = btn };
        rs_win_session_enqueue_input(vw->sess, &pcmd);
        rs_win_session_enqueue_input(vw->sess, &rcmd);
    }
}

void rs_viewer_send_key(rs_viewer_win_t *vw, bool down, WPARAM wp, LPARAM lp) {
    if (vw->sess == nullptr) return;
    uint32_t sc = rs_win_lparam_to_xt_scancode((uint32_t)wp, (uint32_t)lp);
    if (sc == 0u) return;
    rs_win_input_cmd_t cmd = { .kind = down ? RS_INP_CMD_KEY_DOWN : RS_INP_CMD_KEY_UP, .u1 = sc };
    rs_win_session_enqueue_input(vw->sess, &cmd);
}

void rs_viewer_send_release_all(rs_viewer_win_t *vw) {
    if (vw->sess == nullptr) return;
    rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_RELEASE_ALL };
    rs_win_session_enqueue_input(vw->sess, &cmd);
}

void rs_viewer_forward_mouse_move(rs_viewer_win_t *vw, int cx, int cy) {
    if (vw->sess == nullptr) return;
    int hover_band = rs_win_scale_px(6, rs_win_get_dpi(vw->hwnd));
    /* The 6 px hover band and the toolbar handle are alternatives (R3.10): the handle wins. */
    if (!vw->tb_pinned && !vw->app->settings.toolbar_handle && cy >= 0 && cy <= hover_band) {
        if (!vw->tb_floating_vis) {
            vw->tb_floating_vis = true;
            vw->tb_by_handle = false;
            rs_viewer_layout_toolbar(vw);
            SetTimer(vw->hwnd, IDT_TB_AUTOHIDE, 150u, nullptr);
        }
    }

    uint32_t gw = 0u, gh = 0u;
    if (!rs_viewer_guest_size(vw, &gw, &gh)) return;

    if (rs_win_session_is_abs_mouse(vw->sess)) {
        RECT cr;
        GetClientRect(vw->hwnd, &cr);
        rs_viewport_layout_t vp = rs_viewer_layout_calc(vw, cr.right, cr.bottom, gw, gh);
        uint32_t gx = 0u, gy = 0u;
        if (rs_map_client_to_guest_viewport(cx, cy, &vp, gw, gh, &gx, &gy)) {
            rs_win_input_cmd_t cmd = {
                .kind = RS_INP_CMD_MOUSE_POS,
                .u1 = gx,
                .u2 = gy,
                .u8 = rs_viewer_shown_display_id(vw),
            };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
    } else if (vw->captured && !vw->raw_mouse_registered &&
               rs_win_session_get_mouse_mode(vw->sess) == RS_SPICE_MOUSE_MODE_SERVER) {
        if (vw->have_last_pt) {
            int dx = cx - vw->last_pt.x;
            int dy = cy - vw->last_pt.y;
            if (dx != 0 || dy != 0) {
                rs_win_input_cmd_t cmd = {
                    .kind = RS_INP_CMD_MOUSE_MOTION,
                    .dx = dx,
                    .dy = dy,
                };
                rs_win_session_enqueue_input(vw->sess, &cmd);
            }
        }
        vw->last_pt = (POINT){ cx, cy };
        vw->have_last_pt = true;
    }
}

void rs_viewer_handle_raw_input(rs_viewer_win_t *vw, LPARAM lp) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting ||
        !vw->captured || rs_win_session_get_mouse_mode(vw->sess) != RS_SPICE_MOUSE_MODE_SERVER) {
        return;
    }
    RAWINPUT raw;
    UINT sz = sizeof(raw);
    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &raw, &sz, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
        raw.header.dwType == RIM_TYPEMOUSE &&
        (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0u) {
        int dx = (int)raw.data.mouse.lLastX;
        int dy = (int)raw.data.mouse.lLastY;
        if (dx != 0 || dy != 0) {
            rs_win_input_cmd_t cmd = {
                .kind = RS_INP_CMD_MOUSE_MOTION,
                .dx = dx,
                .dy = dy,
            };
            rs_win_session_enqueue_input(vw->sess, &cmd);
        }
    }
}

#endif /* _WIN32 */
