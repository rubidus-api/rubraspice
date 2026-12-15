/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "win_webdav.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    RS_WIN_WD_PATH_CAP      = 2048u,
    RS_WIN_WD_MAX_DEL_DEPTH = 64u,
};

struct rs_win_webdav_fs {
    wchar_t          root_w[RS_WIN_WD_PATH_CAP];
    size_t           root_len;
    _Atomic uint64_t tmp_seq;
};

typedef struct {
    HANDLE  hf;
    wchar_t tmp_path[RS_WIN_WD_PATH_CAP];
    wchar_t dst_path[RS_WIN_WD_PATH_CAP];
} rs_win_put_handle_t;

typedef struct {
    HANDLE   hf;
    uint64_t cur_offset;
} rs_win_get_handle_t;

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

    wchar_t rel_w[RS_WIN_WD_PATH_CAP];
    int wn = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, rel_path, -1, rel_w, (int)RS_WIN_WD_PATH_CAP);
    if (wn <= 0) return PROVEN_ERR_INVALID_FORMAT;

    size_t pos = ctx->root_len;
    bool need_sep = (pos > 0u && out_w[pos - 1u] != L'\\');
    if (pos + (need_sep ? 1u : 0u) + (size_t)wn > out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (need_sep) out_w[pos++] = L'\\';
    for (int i = 0; i < wn - 1; ++i) {
        wchar_t ch = rel_w[i];
        if (ch == L'/') ch = L'\\';
        out_w[pos++] = ch;
    }
    out_w[pos] = L'\0';

    /* Walk path segments and block any reparse points/symlinks inside the jail */
    size_t walk_start = (ctx->root_len > 0u && ctx->root_w[ctx->root_len - 1u] == L'\\')
        ? ctx->root_len
        : (ctx->root_len + 1u);
    for (size_t i = walk_start; i <= pos; ++i) {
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

    wchar_t path_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, RS_WIN_WD_PATH_CAP);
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

    wchar_t dir_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, dir_w, RS_WIN_WD_PATH_CAP - 4u);
    if (!proven_is_ok(err)) return err;
    size_t dlen = wcslen(dir_w);
    bool add_sep = (dlen > 0u && dir_w[dlen - 1u] != L'\\');
    if (dlen + (add_sep ? 1u : 0u) + 2u >= RS_WIN_WD_PATH_CAP) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (add_sep) dir_w[dlen++] = L'\\';
    dir_w[dlen] = L'*';
    dir_w[dlen + 1u] = L'\0';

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

    wchar_t path_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, RS_WIN_WD_PATH_CAP);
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

static proven_err_t rs_win_wd_get_open(
    void *vctx,
    const char *rel_path,
    void **out_handle,
    rs_webdav_entry_t *out_stat) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    if (rel_path == nullptr || out_handle == nullptr || out_stat == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_handle = nullptr;
    memset(out_stat, 0, sizeof(*out_stat));
    if (rel_path[0] == '\0') {
        return rs_win_wd_stat(vctx, rel_path, out_stat);
    }

    wchar_t path_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, RS_WIN_WD_PATH_CAP);
    if (!proven_is_ok(err)) return err;

    HANDLE hf = CreateFileW(
        path_w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        DWORD we = GetLastError();
        if (we == ERROR_ACCESS_DENIED) {
            rs_webdav_entry_t st_dir = { 0 };
            if (proven_is_ok(rs_win_wd_stat(vctx, rel_path, &st_dir)) && st_dir.is_dir) {
                *out_stat = st_dir;
                return PROVEN_OK;
            }
        }
        return rs_map_win_err(we);
    }

    BY_HANDLE_FILE_INFORMATION info = { 0 };
    if (!GetFileInformationByHandle(hf, &info)) {
        DWORD we = GetLastError();
        CloseHandle(hf);
        return rs_map_win_err(we);
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        CloseHandle(hf);
        return PROVEN_ERR_PERMISSION;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
        CloseHandle(hf);
        rs_rel_basename(rel_path, out_stat->name);
        out_stat->is_dir = true;
        out_stat->mtime_unix = rs_filetime_to_unix(info.ftLastWriteTime);
        return PROVEN_OK;
    }

    rs_win_get_handle_t *gh = (rs_win_get_handle_t *)calloc(1u, sizeof(*gh));
    if (gh == nullptr) {
        CloseHandle(hf);
        return PROVEN_ERR_NOMEM;
    }
    gh->hf = hf;
    gh->cur_offset = 0u;
    rs_rel_basename(rel_path, out_stat->name);
    out_stat->is_dir = false;
    out_stat->size = (((uint64_t)info.nFileSizeHigh) << 32) | (uint64_t)info.nFileSizeLow;
    out_stat->mtime_unix = rs_filetime_to_unix(info.ftLastWriteTime);
    *out_handle = gh;
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_get_read(
    void *vctx,
    void *handle,
    uint64_t offset,
    uint8_t *buf,
    size_t want,
    size_t *out_read) {
    (void)vctx;
    rs_win_get_handle_t *gh = (rs_win_get_handle_t *)handle;
    if (gh == nullptr || gh->hf == INVALID_HANDLE_VALUE || buf == nullptr || out_read == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_read = 0u;
    if (offset != gh->cur_offset) {
        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)offset;
        if (!SetFilePointerEx(gh->hf, li, nullptr, FILE_BEGIN)) {
            return rs_map_win_err(GetLastError());
        }
        gh->cur_offset = offset;
    }
    DWORD to_read = (want > 0x7fffffffu) ? 0x7fffffffu : (DWORD)want;
    DWORD got = 0u;
    if (!ReadFile(gh->hf, buf, to_read, &got, nullptr)) {
        return rs_map_win_err(GetLastError());
    }
    gh->cur_offset += (uint64_t)got;
    *out_read = (size_t)got;
    return PROVEN_OK;
}

static void rs_win_wd_get_close(void *vctx, void *handle) {
    (void)vctx;
    rs_win_get_handle_t *gh = (rs_win_get_handle_t *)handle;
    if (gh == nullptr) return;
    if (gh->hf != INVALID_HANDLE_VALUE) {
        CloseHandle(gh->hf);
        gh->hf = INVALID_HANDLE_VALUE;
    }
    free(gh);
}

static proven_err_t rs_win_wd_put_open(
    void *vctx,
    const char *rel_path,
    void **out_handle,
    bool *out_existed) {
    rs_win_webdav_fs_t *ctx = (rs_win_webdav_fs_t *)vctx;
    if (out_handle == nullptr || out_existed == nullptr || rel_path == nullptr || rel_path[0] == '\0') {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_handle = nullptr;

    wchar_t dst_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, dst_w, RS_WIN_WD_PATH_CAP);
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
    size_t dlen = wcslen(dst_w);
    if (dlen >= RS_WIN_WD_PATH_CAP) {
        free(ph);
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    memcpy(ph->dst_path, dst_w, (dlen + 1u) * sizeof(wchar_t));
    uint64_t seq = atomic_fetch_add_explicit(&ctx->tmp_seq, 1u, memory_order_relaxed) + 1u;
    int tn = _snwprintf(
        ph->tmp_path, RS_WIN_WD_PATH_CAP,
        L"%ls.rstmp.%lu.%llu", dst_w, (unsigned long)GetCurrentProcessId(), (unsigned long long)seq);
    if (tn <= 0 || (size_t)tn >= RS_WIN_WD_PATH_CAP) {
        free(ph);
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    ph->hf = CreateFileW(
        ph->tmp_path, GENERIC_WRITE, 0u, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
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
        DWORD da = GetFileAttributesW(ph->dst_path);
        if (da != INVALID_FILE_ATTRIBUTES &&
            (da & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
            res = PROVEN_ERR_PERMISSION;
            DeleteFileW(ph->tmp_path);
        } else if (!MoveFileExW(ph->tmp_path, ph->dst_path, MOVEFILE_REPLACE_EXISTING)) {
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
    wchar_t path_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, RS_WIN_WD_PATH_CAP);
    if (!proven_is_ok(err)) return err;
    if (!CreateDirectoryW(path_w, nullptr)) return rs_map_win_err(GetLastError());
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_remove_tree(const wchar_t *path_w, unsigned depth) {
    if (depth >= RS_WIN_WD_MAX_DEL_DEPTH) return PROVEN_ERR_OUT_OF_BOUNDS;
    DWORD attr = GetFileAttributesW(path_w);
    if (attr == INVALID_FILE_ATTRIBUTES) return rs_map_win_err(GetLastError());
    if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) return PROVEN_ERR_PERMISSION;
    if ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        return DeleteFileW(path_w) ? PROVEN_OK : rs_map_win_err(GetLastError());
    }

    wchar_t *pattern = (wchar_t *)calloc(RS_WIN_WD_PATH_CAP, sizeof(wchar_t));
    wchar_t *child = (wchar_t *)calloc(RS_WIN_WD_PATH_CAP, sizeof(wchar_t));
    if (pattern == nullptr || child == nullptr) {
        free(pattern);
        free(child);
        return PROVEN_ERR_NOMEM;
    }
    size_t plen = wcslen(path_w);
    bool add_sep = (plen > 0u && path_w[plen - 1u] != L'\\');
    int pn = add_sep
        ? _snwprintf(pattern, RS_WIN_WD_PATH_CAP, L"%ls\\*", path_w)
        : _snwprintf(pattern, RS_WIN_WD_PATH_CAP, L"%ls*", path_w);
    if (pn <= 0 || (size_t)pn >= RS_WIN_WD_PATH_CAP) {
        free(pattern);
        free(child);
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    WIN32_FIND_DATAW fd = { 0 };
    HANDLE hfind = FindFirstFileW(pattern, &fd);
    proven_err_t err = PROVEN_OK;
    if (hfind == INVALID_HANDLE_VALUE) {
        DWORD we = GetLastError();
        if (we != ERROR_FILE_NOT_FOUND) err = rs_map_win_err(we);
    } else {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                err = PROVEN_ERR_PERMISSION;
                break;
            }
            int cn = add_sep
                ? _snwprintf(child, RS_WIN_WD_PATH_CAP, L"%ls\\%ls", path_w, fd.cFileName)
                : _snwprintf(child, RS_WIN_WD_PATH_CAP, L"%ls%ls", path_w, fd.cFileName);
            if (cn <= 0 || (size_t)cn >= RS_WIN_WD_PATH_CAP) {
                err = PROVEN_ERR_OUT_OF_BOUNDS;
                break;
            }
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                err = rs_win_wd_remove_tree(child, depth + 1u);
            } else if (!DeleteFileW(child)) {
                err = rs_map_win_err(GetLastError());
            }
            if (!proven_is_ok(err)) break;
        } while (FindNextFileW(hfind, &fd));
        FindClose(hfind);
    }

    free(pattern);
    free(child);
    if (!proven_is_ok(err)) return err;
    if (!RemoveDirectoryW(path_w)) return rs_map_win_err(GetLastError());
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_remove(void *vctx, const char *rel_path) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    if (rel_path == nullptr || rel_path[0] == '\0') return PROVEN_ERR_PERMISSION;
    wchar_t path_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, rel_path, path_w, RS_WIN_WD_PATH_CAP);
    if (!proven_is_ok(err)) return err;
    return rs_win_wd_remove_tree(path_w, 0u);
}

static proven_err_t rs_win_wd_move(void *vctx, const char *src_rel, const char *dst_rel, bool overwrite) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    wchar_t src_w[RS_WIN_WD_PATH_CAP], dst_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, src_rel, src_w, RS_WIN_WD_PATH_CAP);
    if (!proven_is_ok(err)) return err;
    err = rs_resolve_rel_path(ctx, dst_rel, dst_w, RS_WIN_WD_PATH_CAP);
    if (!proven_is_ok(err)) return err;
    if (!MoveFileExW(src_w, dst_w, overwrite ? MOVEFILE_REPLACE_EXISTING : 0u)) {
        return rs_map_win_err(GetLastError());
    }
    return PROVEN_OK;
}

static proven_err_t rs_win_wd_copy(void *vctx, const char *src_rel, const char *dst_rel, bool overwrite) {
    const rs_win_webdav_fs_t *ctx = (const rs_win_webdav_fs_t *)vctx;
    wchar_t src_w[RS_WIN_WD_PATH_CAP], dst_w[RS_WIN_WD_PATH_CAP];
    proven_err_t err = rs_resolve_rel_path(ctx, src_rel, src_w, RS_WIN_WD_PATH_CAP);
    if (!proven_is_ok(err)) return err;
    err = rs_resolve_rel_path(ctx, dst_rel, dst_w, RS_WIN_WD_PATH_CAP);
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

    wchar_t raw_w[RS_WIN_WD_PATH_CAP];
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, share_dir_utf8, -1, raw_w, (int)RS_WIN_WD_PATH_CAP) <= 0) {
        return false;
    }
    wchar_t full_w[RS_WIN_WD_PATH_CAP];
    DWORD fn = GetFullPathNameW(raw_w, RS_WIN_WD_PATH_CAP, full_w, nullptr);
    if (fn == 0u || fn >= RS_WIN_WD_PATH_CAP) return false;

    wchar_t ext_w[RS_WIN_WD_PATH_CAP];
    if (wcsncmp(full_w, L"\\\\?\\", 4u) == 0) {
        wcsncpy(ext_w, full_w, RS_WIN_WD_PATH_CAP - 1u);
        ext_w[RS_WIN_WD_PATH_CAP - 1u] = L'\0';
    } else if (wcsncmp(full_w, L"\\\\", 2u) == 0) {
        int en = _snwprintf(ext_w, RS_WIN_WD_PATH_CAP, L"\\\\?\\UNC\\%ls", full_w + 2);
        if (en <= 0 || (size_t)en >= RS_WIN_WD_PATH_CAP) return false;
    } else {
        int en = _snwprintf(ext_w, RS_WIN_WD_PATH_CAP, L"\\\\?\\%ls", full_w);
        if (en <= 0 || (size_t)en >= RS_WIN_WD_PATH_CAP) return false;
    }

    size_t elen = wcslen(ext_w);
    while (elen > 8u && (ext_w[elen - 1u] == L'\\' || ext_w[elen - 1u] == L'/')) {
        ext_w[--elen] = L'\0';
    }
    if (elen == 8u && ext_w[5] == L':' && ext_w[6] == L'\\' &&
        (ext_w[7] == L'\\' || ext_w[7] == L'/')) {
        ext_w[--elen] = L'\0';
    }

    DWORD attr = GetFileAttributesW(ext_w);
    if (attr == INVALID_FILE_ATTRIBUTES ||
        (attr & FILE_ATTRIBUTE_DIRECTORY) == 0u ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        return false;
    }

    rs_win_webdav_fs_t *ctx = (rs_win_webdav_fs_t *)calloc(1u, sizeof(*ctx));
    if (ctx == nullptr) return false;
    memcpy(ctx->root_w, ext_w, (elen + 1u) * sizeof(wchar_t));
    ctx->root_len = elen;

    *out_ctx = ctx;
    out_vtable->ctx = ctx;
    out_vtable->stat = rs_win_wd_stat;
    out_vtable->list_dir = rs_win_wd_list_dir;
    out_vtable->read_range = rs_win_wd_read_range;
    out_vtable->get_open = rs_win_wd_get_open;
    out_vtable->get_read = rs_win_wd_get_read;
    out_vtable->get_close = rs_win_wd_get_close;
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
