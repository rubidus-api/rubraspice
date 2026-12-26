/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <limits.h>
#include <string.h>
#include <wchar.h>

static bool rs_open_clipboard_retry(HWND hwnd) {
    for (int i = 0; i < 5; ++i) {
        if (OpenClipboard(hwnd)) return true;
        if (i + 1 < 5) Sleep(10u);
    }
    return false;
}

void rs_viewer_handle_clipboard_update(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting || vw->clip_self_update) return;
    rs_clipboard_mode_t cm = vw->app->settings.clipboard_mode;
    if (cm != RS_CLIP_BIDIRECTIONAL && cm != RS_CLIP_HOST_TO_GUEST) return;
    DWORD seq = GetClipboardSequenceNumber();
    if (seq != 0u && seq == vw->last_self_clip_seq) return;
    if (GetClipboardOwner() == vw->hwnd) return;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        rs_win_session_clear_host_clipboard(vw->sess);
        return;
    }
    if (!rs_open_clipboard_retry(vw->hwnd)) return;

    HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
    if (hdata != nullptr) {
        SIZE_T raw_bytes = GlobalSize(hdata);
        size_t max_w = raw_bytes / sizeof(wchar_t);
        const wchar_t *ws = (const wchar_t *)GlobalLock(hdata);
        if (ws != nullptr && max_w > 0u) {
            size_t wlen = wcsnlen(ws, max_w);
            if (wlen > 0u && wlen <= (size_t)INT_MAX) {
                int need = WideCharToMultiByte(CP_UTF8, 0, ws, (int)wlen, nullptr, 0, nullptr, nullptr);
                if (need > 0 && need <= 2 * 1024 * 1024) {
                    proven_result_mem_mut_t buf = vw->app->alloc.alloc_fn(vw->app->alloc.ctx, (size_t)need, 1u);
                    if (proven_is_ok(buf.err)) {
                        int n = WideCharToMultiByte(
                            CP_UTF8, 0, ws, (int)wlen, (char *)buf.value.ptr, need, nullptr, nullptr);
                        if (n > 0) {
                            rs_win_session_set_host_clipboard_utf8(
                                vw->sess, (const char *)buf.value.ptr, (size_t)n);
                        }
                        SecureZeroMemory(buf.value.ptr, (size_t)need);
                        vw->app->alloc.free_fn(vw->app->alloc.ctx, buf.value.ptr);
                    }
                } else if (need > 0) {   /* the guest must not go on pasting the text before it */
                    rs_win_session_clear_host_clipboard(vw->sess);
                    rs_win_log_append_utf8("WARN", "[Clipboard] The copied text is over 2 MiB: not given to the guest");
                }
            }
        }
        if (ws != nullptr) GlobalUnlock(hdata);
    }
    CloseClipboard();
}

void rs_viewer_apply_guest_clipboard(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting) return;
    rs_clipboard_mode_t cm = vw->app->settings.clipboard_mode;
    if (cm != RS_CLIP_BIDIRECTIONAL && cm != RS_CLIP_GUEST_TO_HOST) return;
    if (!rs_open_clipboard_retry(vw->hwnd)) return;

    char *utf8 = nullptr;
    size_t len = 0u;
    if (!rs_win_session_take_guest_clipboard_utf8(vw->sess, &utf8, &len)) {
        CloseClipboard();
        return;
    }

    if (len > 0u && len <= (size_t)INT_MAX) {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, nullptr, 0);
        if (wlen > 0) {
            SIZE_T hbytes = ((SIZE_T)wlen + 1u) * sizeof(wchar_t);
            HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, hbytes);
            if (hg != nullptr) {
                wchar_t *dst = (wchar_t *)GlobalLock(hg);
                if (dst != nullptr) {
                    int conv = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, dst, wlen);
                    if (conv > 0) {
                        dst[conv] = L'\0';
                        GlobalUnlock(hg);
                        vw->clip_self_update = true;
                        EmptyClipboard();
                        if (SetClipboardData(CF_UNICODETEXT, hg) != nullptr) {
                            hg = nullptr;
                            vw->last_self_clip_seq = GetClipboardSequenceNumber();
                        }
                        vw->clip_self_update = false;
                    } else {
                        SecureZeroMemory(dst, hbytes);
                        GlobalUnlock(hg);
                    }
                }
                if (hg != nullptr) GlobalFree(hg);
            }
        }
    }
    CloseClipboard();
    if (len > 0u) SecureZeroMemory(utf8, len);
    rs_win_session_free_buf(vw->sess, utf8);
}

#endif /* _WIN32 */
