/* SPDX-License-Identifier: MIT */
#ifdef _WIN32
#include <windows.h>

#include "rs_cli_os.h"
#include "rs_spice_proto.h"
#include "rs_video.h"
#include "win_codec.h"

#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static UINT g_old_cp;

void rs_cli_os_begin(void) {
    /* The lines are UTF-8 with a bare LF, as on Linux, also into a pipe or a file. */
    (void)_setmode(_fileno(stdout), _O_BINARY);
    DWORD mode = 0u;
    if (GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) || GetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), &mode)) {
        g_old_cp = GetConsoleOutputCP();
        (void)SetConsoleOutputCP(CP_UTF8);
    }
}

void rs_cli_os_end(void) {
    if (g_old_cp != 0u) (void)SetConsoleOutputCP(g_old_cp);
}

/* A pipe or a console cannot be waited for and read without blocking, so a thread reads one piece at a
 * time and waits until it is taken. It ends with the program. */
static struct {
    HANDLE full, empty;
    char   buf[1024];
    DWORD  have, taken;
    bool   end, started;
} g_in;

static DWORD WINAPI rs_cli_stdin_thread(LPVOID arg) {
    (void)arg;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0u;
    bool console = GetConsoleMode(in, &mode) != 0;
    for (;;) {
        DWORD n = 0u;
        BOOL ok;
        if (console) {   /* typed text arrives as UTF-16 */
            wchar_t w[256];
            DWORD wn = 0u;
            ok = ReadConsoleW(in, w, 256u, &wn, nullptr);
            if (ok && wn > 0u && w[0] == 0x1au) wn = 0u;   /* Ctrl+Z, Enter */
            if (ok && wn > 0u) n = (DWORD)WideCharToMultiByte(CP_UTF8, 0u, w, (int)wn, g_in.buf, (int)sizeof(g_in.buf), nullptr, nullptr);
        } else {
            do {   /* a write of nothing into a pipe reads as nothing; the end is an error, or nothing from what is no real pipe (a socket, Wine) */
                ok = ReadFile(in, g_in.buf, (DWORD)sizeof(g_in.buf), &n, nullptr);
            } while (ok && n == 0u && GetFileType(in) == FILE_TYPE_PIPE && PeekNamedPipe(in, nullptr, 0u, nullptr, nullptr, nullptr));
        }
        g_in.end = !ok || n == 0u;
        g_in.have = g_in.end ? 0u : n;
        g_in.taken = 0u;
        SetEvent(g_in.full);
        if (g_in.end) return 0u;
        WaitForSingleObject(g_in.empty, INFINITE);
    }
}

int rs_cli_os_stdin(char *buf, size_t cap, uint32_t wait_ms) {
    if (!g_in.started) {
        g_in.started = true;
        g_in.full = CreateEventW(nullptr, TRUE, FALSE, nullptr);    /* stays set while there is something, or the end */
        g_in.empty = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HANDLE t = g_in.full != nullptr && g_in.empty != nullptr ? CreateThread(nullptr, 0u, rs_cli_stdin_thread, nullptr, 0u, nullptr) : nullptr;
        if (t == nullptr) return -1;
        CloseHandle(t);
    }
    if (g_in.full == nullptr || WaitForSingleObject(g_in.full, wait_ms) != WAIT_OBJECT_0) return 0;
    if (g_in.end) return -1;
    size_t n = g_in.have - g_in.taken;
    if (n > cap) n = cap;
    memcpy(buf, g_in.buf + g_in.taken, n);
    g_in.taken += (DWORD)n;
    if (g_in.taken == g_in.have) {
        ResetEvent(g_in.full);
        SetEvent(g_in.empty);
    }
    return (int)n;
}

bool rs_cli_os_fd_ok(int fd) { return _get_osfhandle(fd) != -1; }

int rs_cli_os_open_secret(const char *path) { return _open(path, _O_RDONLY | _O_BINARY | _O_NOINHERIT); }

bool rs_cli_os_ask_password(char *pw, size_t cap, char *why, size_t why_cap) {
    HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0u, nullptr);
    HANDLE out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0u, nullptr);
    DWORD old = 0u, n = 0u;
    bool ok = in != INVALID_HANDLE_VALUE && out != INVALID_HANDLE_VALUE && GetConsoleMode(in, &old);
    if (!ok) {
        snprintf(why, why_cap, "no console to ask for the password: use --password-env, --password-file or --password-fd");
    } else {
        wchar_t w[512];
        (void)WriteConsoleW(out, L"SPICE password: ", 16u, &n, nullptr);
        (void)SetConsoleMode(in, ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
        n = 0u;
        ok = ReadConsoleW(in, w, 512u, &n, nullptr) != 0;
        (void)SetConsoleMode(in, old);
        bool whole = ok && n > 0u && w[n - 1u] == L'\n';   /* else longer than fits */
        while (n > 0u && (w[n - 1u] == L'\n' || w[n - 1u] == L'\r')) --n;
        int b = whole && n > 0u ? WideCharToMultiByte(CP_UTF8, 0u, w, (int)n, pw, (int)cap - 1, nullptr, nullptr) : 0;
        SecureZeroMemory(w, sizeof(w));
        ok = whole && (n == 0u || b > 0);
        pw[ok ? b : 0] = '\0';
        (void)WriteConsoleW(out, L"\r\n", 2u, &n, nullptr);
        if (!ok) snprintf(why, why_cap, "no password was read");
    }
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    return ok;
}

bool rs_cli_os_file_size(FILE *f, uint64_t *size) {
    struct _stat64 st;
    if (_fstat64(_fileno(f), &st) != 0 || (st.st_mode & _S_IFMT) != _S_IFREG) return false;
    *size = (uint64_t)st.st_size;
    return true;
}

struct rs_cli_dec {
    rs_win_codec_ctx_t *codec;
    uint32_t            mask;
};

rs_cli_dec_t *rs_cli_dec_open(char *why, size_t why_cap) {
    rs_cli_dec_t *d = calloc(1u, sizeof(*d));
    if (d == nullptr || !proven_is_ok(rs_win_codec_create(&d->codec)) || d->codec == nullptr) {
        snprintf(why, why_cap, "Windows Imaging Component did not start");
        free(d);
        return nullptr;
    }
    d->mask = rs_win_codec_probe_video_decoders() | RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_MJPEG);
    return d;
}

void rs_cli_dec_close(rs_cli_dec_t *d) {
    if (d == nullptr) return;
    rs_win_codec_destroy(d->codec);
    free(d);
}

uint32_t rs_cli_dec_video_mask(const rs_cli_dec_t *d) { return d != nullptr ? d->mask : 0u; }
const char *rs_cli_dec_text(const rs_cli_dec_t *d) { return d != nullptr ? "Windows (WIC, Media Foundation)" : ""; }

void rs_cli_dec_attach(void *ctx, rs_display_state_t *disp) {
    rs_cli_dec_t *d = ctx;
    disp->decode_jpeg_fn = rs_win_decode_jpeg;
    disp->decode_video_fn = rs_win_decode_video;
    disp->stream_destroy_fn = rs_win_codec_destroy_stream;
    disp->stream_destroy_all_fn = rs_win_codec_destroy_all_streams;
    disp->cb_ctx = d->codec;
}

#endif /* _WIN32 */
