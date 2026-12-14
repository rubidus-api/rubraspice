/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "win_webdav.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct rs_win_webdav_fs {
    wchar_t root_w[1024];
    size_t  root_len;
};

typedef struct {
    HANDLE  hf;
    wchar_t tmp_path[1024];
    wchar_t dst_path[1024];
} rs_win_put_handle_t;

static proven_err_t rs_map_win_err(DWORD we) {
    switch (we) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return PROVEN_ERR_NOT_FOUND;
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
        return PROVEN_ERR_EXISTS;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
        return PROVEN_ERR_PERMISSION;
    case ERROR_DIR_NOT_EMPTY:
        return PROVEN_ERR_BUSY;
    default:
        return PROVEN_ERR_IO;
    }
}

static int64_t rs_filetime_to_unix(FILETIME ft) {
    uint64_t t = (((uint64_t)ft.dwHighDateTime) << 32) | (uint64_t)ft.dwLowDateTime;
    uint64_t sec = t / 10000000ULL;
    if (sec < 11644473600ULL) return 0;
    return (int64_t)(sec - 11644473600ULL);
}

static proven_err_t rs_resolve_rel_path(
    const rs_win_webdav_fs_t *ctx,
    const char *rel_path,
    wchar_t *out_w,
    size_t out_cap) {
    if (ctx == nullptr || rel_path == nullptr || out_w == nullptr || out_cap == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (ctx->root_len + 1u > out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    memcpy(out_w, ctx->root_w, (ctx->root_len + 1u) * sizeof(wchar_t));
    if (rel_path[0] == '\0') {
        DWORD ra = GetFileAttributesW(out_w);
        if (ra == INVALID_FILE_ATTRIBUTES || (ra & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
            return PROVEN_ERR_PERMISSION;
        }
        return PROVEN_OK;
    }

    wchar_t rel_w[1024];
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, rel_path, -1, rel_w, 1024);
    if (wn <= 0) return PROVEN_ERR_INVALID_FORMAT;

    size_t pos = ctx->root_len;
    if (pos + (size_t)wn + 1u >= out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    out_w[pos++] = L'\\';
    for (int i = 0; i < wn - 1; ++i) {
        wchar_t ch = rel_w[i];
        if (ch == L'/') ch = L'\\';
        out_w[pos++] = ch;
    }
    out_w[pos] = L'\0';

    /* Walk path segments and block any reparse points/symlinks inside the jail */
    for (size_t i = ctx->root_len + 1u; i <= pos; ++i) {
        if (out_w[i] == L'\\' || out_w[i] == L'\0') {
            wchar_t saved = out_w[i];
            out_w[i] = L'\0';
            DWORD attr = GetFileAttributesW(out_w);
            out_w[i] = saved;
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                return PROVEN_ERR_PERMISSION;
            }
        }
    }
    return PROVEN_OK;
}

static void rs_rel_basename(const char *rel_path, char out[260]) {
    if (rel_path == nullptr || rel_path[0] == '\0') {
        out[0] = '\0';
        return;
    }
    const char *sl = strrchr(rel_path, '/');
    const char *base = (sl != nullptr) ? (sl + 1u) : rel_path;
    snprintf(out, 260u, "%s", base);
}

static proven_err_t rs_win_wd_stat(void *vctx, const char *rel_path, rs_webdav_entry_t *out) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    if (out == nullptr) return PROVEN_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));

    wchar_t path_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, 1024u);
    if (!proven_is_ok(err)) return err;

    WIN32_FILE_ATTRIBUTE_DATA fad = { 0 };
    if (!GetFileAttributesExW(path_w, GetFileExInfoStandard, &fad)) {
        return rs_map_win_err(GetLastError());
    }
    if ((fad.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        return PROVEN_ERR_PERMISSION;
    }
    rs_rel_basename(rel_path, out->name);
    out->is_dir = ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u);
    out->size = out->is_dir
        ? 0u
        : ((((uint64_t)fad.nFileSizeHigh) << 32) | (uint64_t)fad.nFileSizeLow);
    out->mtime_unix = rs_filetime_to_unix(fad.ftLastWriteTime);
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_list_dir(
    void *vctx,
    const char *rel_path,
    rs_webdav_entry_t *out,
    size_t cap,
    size_t *out_count) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    if (out == nullptr || out_count == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_count = 0u;

    wchar_t dir_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, dir_w, 1020u);
    if (!proven_is_ok(err)) return err;
    size_t dlen = wcslen(dir_w);
    if (dlen + 3u >= 1024u) return PROVEN_ERR_OUT_OF_BOUNDS;
    dir_w[dlen] = L'\\';
    dir_w[dlen + 1u] = L'*';
    dir_w[dlen + 2u] = L'\0';

    WIN32_FIND_DATAW fd = { 0 };
    HANDLE hf = FindFirstFileW(dir_w, &fd);
    if (hf == INVALID_HANDLE_VALUE) {
        DWORD we = GetLastError();
        return (we == ERROR_FILE_NOT_FOUND) ? PROVEN_OK : rs_map_win_err(we);
    }

    size_t n = 0u;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) continue;
        if (n >= cap) break;
        int u8n = WideCharToMultiByte(
            CP_UTF8, 0, fd.cFileName, -1, out[n].name, (int)sizeof(out[n].name), nullptr, nullptr);
        if (u8n <= 0) continue;
        out[n].is_dir = ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u);
        out[n].size = out[n].is_dir
            ? 0u
            : ((((uint64_t)fd.nFileSizeHigh) << 32) | (uint64_t)fd.nFileSizeLow);
        out[n].mtime_unix = rs_filetime_to_unix(fd.ftLastWriteTime);
        ++n;
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
    *out_count = n;
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_read_range(
    void *vctx,
    const char *rel_path,
    uint64_t offset,
    uint8_t *buf,
    size_t want,
    size_t *out_read) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    if (buf == nullptr || out_read == nullptr) return PROVEN_ERR_INVALID_ARG;
    *out_read = 0u;

    wchar_t path_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, 1024u);
    if (!proven_is_ok(err)) return err;

    HANDLE hf = CreateFileW(
        path_w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return rs_map_win_err(GetLastError());

    BY_HANDLE_FILE_INFORMATION info = { 0 };
    if (!GetFileInformationByHandle(hf, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        CloseHandle(hf);
        return PROVEN_ERR_PERMISSION;
    }

    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(hf, li, nullptr, FILE_BEGIN)) {
        DWORD we = GetLastError();
        CloseHandle(hf);
        return rs_map_win_err(we);
    }

    DWORD to_read = (want > 0x7fffffffu) ? 0x7fffffffu : (DWORD)want;
    DWORD got = 0u;
    BOOL ok = ReadFile(hf, buf, to_read, &got, nullptr);
    DWORD we = GetLastError();
    CloseHandle(hf);
    if (!ok) return rs_map_win_err(we);
    *out_read = (size_t)got;
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_put_open(
    void *vctx,
    const char *rel_path,
    void **out_handle,
    bool *out_existed) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    if (out_handle == nullptr || out_existed == nullptr || rel_path == nullptr || rel_path[0] == '\0') {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_handle = nullptr;

    wchar_t dst_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, dst_w, 1024u);
    if (!proven_is_ok(err)) return err;

    DWORD da = GetFileAttributesW(dst_w);
    if (da != INVALID_FILE_ATTRIBUTES) {
        if ((da & FILE_ATTRIBUTE_DIRECTORY) != 0u || (da & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
            return PROVEN_ERR_PERMISSION;
        }
        *out_existed = true;
    } else {
        *out_existed = false;
    }

    rs_win_put_handle_t *ph = (rs_win_put_handle_t *)calloc(1u, sizeof(*ph));
    if (ph == nullptr) return PROVEN_ERR_NOMEM;
    wcsncpy(ph->dst_path, dst_w, 1023u);
    _snwprintf(ph->tmp_path, 1024u, L"%ls.rstmp.%llu", dst_w, (unsigned long long)GetTickCount64());
    ph->tmp_path[1023] = L'\0';

    ph->hf = CreateFileW(
        ph->tmp_path, GENERIC_WRITE, 0u, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (ph->hf == INVALID_HANDLE_VALUE) {
        DWORD we = GetLastError();
        free(ph);
        return rs_map_win_err(we);
    }
    *out_handle = ph;
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_put_write(void *vctx, void *handle, const uint8_t *data, size_t len) {
    (void)vctx;
    rs_win_put_handle_t *ph = (rs_win_put_handle_t *)handle;
    if (ph == nullptr || ph->hf == INVALID_HANDLE_VALUE) return PROVEN_ERR_INVALID_ARG;
    size_t off = 0u;
    while (off < len) {
        DWORD chunk = (len - off > 0x100000u) ? 0x100000u : (DWORD)(len - off);
        DWORD wr = 0u;
        if (!WriteFile(ph->hf, data + off, chunk, &wr, nullptr) || wr == 0u) {
            return rs_map_win_err(GetLastError());
        }
        off += (size_t)wr;
    }
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_put_close(void *vctx, void *handle, bool commit) {
    (void)vctx;
    rs_win_put_handle_t *ph = (rs_win_put_handle_t *)handle;
    if (ph == nullptr) return PROVEN_OK;
    if (ph->hf != INVALID_HANDLE_VALUE) {
        CloseHandle(ph->hf);
        ph->hf = INVALID_HANDLE_VALUE;
    }
    proven_err_t res = PROVEN_OK;
    if (commit) {
        if (!MoveFileExW(ph->tmp_path, ph->dst_path, MOVEFILE_REPLACE_EXISTING)) {
            res = rs_map_win_err(GetLastError());
            DeleteFileW(ph->tmp_path);
        }
    } else {
        DeleteFileW(ph->tmp_path);
    }
    free(ph);
    return res;
}

static proven_err_t rs_win_wd_mkdir(void *vctx, const char *rel_path) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    wchar_t path_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, 1024u);
    if (!proven_is_ok(err)) return err;
    if (!CreateDirectoryW(path_w, nullptr)) return rs_map_win_err(GetLastError());
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_remove(void *vctx, const char *rel_path) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    if (rel_path == nullptr || rel_path[0] == '\0') return PROVEN_ERR_PERMISSION;
    wchar_t path_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, 1024u);
    if (!proven_is_ok(err)) return err;
    DWORD attr = GetFileAttributesW(path_w);
    if (attr == INVALID_FILE_ATTRIBUTES) return rs_map_win_err(GetLastError());
    if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) return PROVEN_ERR_PERMISSION;
    BOOL ok = ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0u)
        ? RemoveDirectoryW(path_w)
        : DeleteFileW(path_w);
    if (!ok) return rs_map_win_err(GetLastError());
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_move(void *vctx, const char *src_rel, const char *dst_rel, bool overwrite) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    wchar_t src_w[1024], dst_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, src_rel, src_w, 1024u);
    if (!proven_is_ok(err)) return err;
    err = rs_resolve_rel_path(ctx, dst_rel, dst_w, 1024u);
    if (!proven_is_ok(err)) return err;
    if (!MoveFileExW(src_w, dst_w, overwrite ? MOVEFILE_REPLACE_EXISTING : 0u)) {
        return rs_map_win_err(GetLastError());
    }
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_copy(void *vctx, const char *src_rel, const char *dst_rel, bool overwrite) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    wchar_t src_w[1024], dst_w[1024];
    proven_err_t err = rs_resolve_rel_path(ctx, src_rel, src_w, 1024u);
    if (!proven_is_ok(err)) return err;
    err = rs_resolve_rel_path(ctx, dst_rel, dst_w, 1024u);
    if (!proven_is_ok(err)) return err;
    if (!CopyFileW(src_w, dst_w, overwrite ? FALSE : TRUE)) {
        return rs_map_win_err(GetLastError());
    }
    return PROVEN_OK;
}

bool rs_win_webdav_fs_open(
    const char *share_dir_utf8,
    rs_win_webdav_fs_t **out_ctx,
    rs_webdav_fs_t *out_vtable) {
    if (share_dir_utf8 == nullptr || share_dir_utf8[0] == '\0' ||
        out_ctx == nullptr || out_vtable == nullptr) {
        return false;
    }
    *out_ctx = nullptr;
    memset(out_vtable, 0, sizeof(*out_vtable));

    wchar_t raw_w[1024];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, share_dir_utf8, -1, raw_w, 1024) <= 0) {
        return false;
    }
    wchar_t full_w[1024];
    DWORD fn = GetFullPathNameW(raw_w, 1024u, full_w, nullptr);
    if (fn == 0u || fn >= 1024u) return false;
    while (fn > 3u && (full_w[fn - 1u] == L'\\' || full_w[fn - 1u] == L'/')) {
        full_w[--fn] = L'\0';
    }
    DWORD attr = GetFileAttributesW(full_w);
    if (attr == INVALID_FILE_ATTRIBUTES ||
        (attr & FILE_ATTRIBUTE_DIRECTORY) == 0u ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        return false;
    }

    rs_win_webdav_fs_t *ctx = (rs_win_webdav_fs_t *)calloc(1u, sizeof(*ctx));
    if (ctx == nullptr) return false;
    wcsncpy(ctx->root_w, full_w, 1023u);
    ctx->root_len = wcslen(ctx->root_w);

    *out_ctx = ctx;
    out_vtable->ctx = ctx;
    out_vtable->stat = rs_win_wd_stat;
    out_vtable->list_dir = rs_win_wd_list_dir;
    out_vtable->read_range = rs_win_wd_read_range;
    out_vtable->put_open = rs_win_wd_put_open;
    out_vtable->put_write = rs_win_wd_put_write;
    out_vtable->put_close = rs_win_wd_put_close;
    out_vtable->mkdir = rs_win_wd_mkdir;
    out_vtable->remove = rs_win_wd_remove;
    out_vtable->move = rs_win_wd_move;
    out_vtable->copy = rs_win_wd_copy;
    return true;
}

void rs_win_webdav_fs_close(rs_win_webdav_fs_t *ctx) {
    free(ctx);
}

#endif /* _WIN32 */
