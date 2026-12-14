/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#include "win_ui_internal.h"

#include <limits.h>
#include <string.h>
#include <wchar.h>

void rs_viewer_handle_clipboard_update(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting || vw->clip_self_update) return;
    rs_clipboard_mode_t cm = vw->app->settings.clipboard_mode;
    if (cm != RS_CLIP_BIDIRECTIONAL && cm != RS_CLIP_HOST_TO_GUEST) return;
    DWORD seq = GetClipboardSequenceNumber();
    if (seq != 0u && seq == vw->last_self_clip_seq) return;
    if (GetClipboardOwner() == vw->hwnd) return;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return;
    if (!OpenClipboard(vw->hwnd)) return;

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
                }
            }
        }
        if (ws != nullptr) GlobalUnlock(hdata);
    }
    CloseClipboard();
}

void rs_viewer_apply_guest_clipboard(rs_viewer_win_t *vw) {
    if (vw == nullptr || vw->sess == nullptr || vw->disconnecting) return;
    char *utf8 = nullptr;
    size_t len = 0u;
    if (!rs_win_session_take_guest_clipboard_utf8(vw->sess, &utf8, &len)) return;

    rs_clipboard_mode_t cm = vw->app->settings.clipboard_mode;
    if ((cm == RS_CLIP_BIDIRECTIONAL || cm == RS_CLIP_GUEST_TO_HOST) &&
        len > 0u && len <= (size_t)INT_MAX) {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, nullptr, 0);
        if (wlen > 0 && OpenClipboard(vw->hwnd)) {
            HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)wlen + 1u) * sizeof(wchar_t));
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
                        GlobalUnlock(hg);
                    }
                }
                if (hg != nullptr) GlobalFree(hg);
            }
            CloseClipboard();
        }
    }
    if (len > 0u) SecureZeroMemory(utf8, len);
    rs_win_session_free_buf(vw->sess, utf8);
}

#endif /* _WIN32 */
