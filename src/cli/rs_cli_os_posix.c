/* SPDX-License-Identifier: MIT */
#ifndef _WIN32
#include "rs_cli_os.h"
#include "rs_ffmpeg.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

void rs_cli_os_begin(void) {}
void rs_cli_os_end(void) {}

int rs_cli_os_stdin(char *buf, size_t cap, uint32_t wait_ms) {
    struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
    if (poll(&pfd, 1, (int)wait_ms) <= 0) return 0;
    ssize_t r = read(STDIN_FILENO, buf, cap);
    if (r > 0) return (int)r;
    return r < 0 && errno == EINTR ? 0 : -1;
}

bool rs_cli_os_fd_ok(int fd) { return fcntl(fd, F_GETFD) >= 0; }

int rs_cli_os_open_secret(const char *path) {
    int f = open(path, O_RDONLY | O_NOCTTY | O_CLOEXEC);
    struct stat st;
    if (f >= 0 && fstat(f, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & (S_IRGRP | S_IROTH)) != 0) {
        fprintf(stderr, "rubraspice-cli: warning: other users can read the password file (chmod 600)\n");
    }
    return f;
}

bool rs_cli_os_ask_password(char *pw, size_t cap, char *why, size_t why_cap) {
    int fd = open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(why, why_cap, "no terminal to ask for the password: use --password-env, --password-file or --password-fd");
        return false;
    }
    struct termios old, quiet;
    bool restore = tcgetattr(fd, &old) == 0;
    if (restore) {
        quiet = old;
        quiet.c_lflag &= (tcflag_t)~(ECHO | ECHONL);
        (void)tcsetattr(fd, TCSAFLUSH, &quiet);
    }
    static const char prompt[] = "SPICE password: ";
    (void)!write(fd, prompt, sizeof(prompt) - 1u);
    size_t n = 0u;
    bool ok = true;
    for (;;) {
        char ch = 0;
        ssize_t r = read(fd, &ch, 1u);
        if (r <= 0 || ch == '\n' || ch == '\r') { ok = r > 0 || n > 0u; break; }
        if (n + 1u >= cap) { ok = false; break; }
        pw[n++] = ch;
    }
    pw[n] = '\0';
    (void)!write(fd, "\n", 1u);
    if (restore) (void)tcsetattr(fd, TCSAFLUSH, &old);
    close(fd);
    if (!ok) snprintf(why, why_cap, "no password was read");
    return ok;
}

bool rs_cli_os_file_size(FILE *f, uint64_t *size) {
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    *size = (uint64_t)st.st_size;
    return true;
}

/* rs_cli_dec_t is the rs_ffmpeg_t itself. */
rs_cli_dec_t *rs_cli_dec_open(char *why, size_t why_cap) { return (rs_cli_dec_t *)rs_ffmpeg_open(why, why_cap); }
void rs_cli_dec_close(rs_cli_dec_t *d) { rs_ffmpeg_close((rs_ffmpeg_t *)d); }
uint32_t rs_cli_dec_video_mask(const rs_cli_dec_t *d) { return rs_ffmpeg_video_mask((const rs_ffmpeg_t *)d); }
const char *rs_cli_dec_text(const rs_cli_dec_t *d) { return rs_ffmpeg_version_text((const rs_ffmpeg_t *)d); }
void rs_cli_dec_attach(void *d, rs_display_state_t *disp) { rs_ffmpeg_attach((rs_ffmpeg_t *)d, disp); }

#endif /* !_WIN32 */
