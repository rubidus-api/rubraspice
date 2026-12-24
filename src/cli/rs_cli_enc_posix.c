/* SPDX-License-Identifier: MIT */
/* Recording on Linux (R6.7, D22): the system's ffmpeg program, started without a shell. Pictures go
 * to its standard input, sound to its descriptor 3. Nothing of FFmpeg is shipped or linked. */
#ifndef _WIN32
#include "rs_cli_enc.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

const bool rs_cli_enc_two_threads = true;

struct rs_cli_enc {
    pthread_mutex_t mx;      /* guards pid */
    pid_t           pid;     /* 0: gone */
    int             fd_v, fd_a;
    FILE           *err;     /* what ffmpeg says */
    const char     *codec;
};

/* The environment without `hide`. The strings stay the environment's own. */
static char **rs_enc_env(const char *hide) {
    size_t n = 0u, k = 0u, len = hide != nullptr ? strlen(hide) : 0u;
    while (environ[n] != nullptr) ++n;
    char **e = calloc(n + 1u, sizeof(*e));
    for (size_t i = 0u; e != nullptr && i < n; ++i) {
        if (len > 0u && strncmp(environ[i], hide, len) == 0 && environ[i][len] == '=') continue;
        e[k++] = environ[i];
    }
    return e;
}

/* Starts ffmpeg with these as descriptors 0, 1, 2 and 3 (-1: /dev/null, and none for 3); every other
 * one is closed in it, and it gets the default signals back. 0 or an errno. */
static int rs_enc_spawn(char *const argv[], const char *hide, const int fd[4], pid_t *pid) {
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    char **env = rs_enc_env(hide);
    if (env == nullptr) return ENOMEM;
    int rc = posix_spawn_file_actions_init(&fa);
    if (rc != 0) { free(env); return rc; }
    rc = posix_spawnattr_init(&at);
    if (rc != 0) { posix_spawn_file_actions_destroy(&fa); free(env); return rc; }
    /* The sources are 3 or above (rs_enc_high), so a target never covers one still needed. */
    for (int i = 0; rc == 0 && i < 4; ++i) {
        if (fd[i] >= 0) rc = posix_spawn_file_actions_adddup2(&fa, fd[i], i);
        else if (i < 3) rc = posix_spawn_file_actions_addopen(&fa, i, "/dev/null", i == 0 ? O_RDONLY : O_WRONLY, 0);
    }
    if (rc == 0) rc = posix_spawn_file_actions_addclosefrom_np(&fa, fd[3] >= 0 ? 4 : 3);
    sigset_t none, dfl;
    sigemptyset(&none);
    sigemptyset(&dfl);
    sigaddset(&dfl, SIGPIPE);
    if (rc == 0) rc = posix_spawnattr_setsigmask(&at, &none);
    if (rc == 0) rc = posix_spawnattr_setsigdefault(&at, &dfl);
    if (rc == 0) rc = posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    if (rc == 0) rc = posix_spawnp(pid, argv[0], &fa, &at, argv, env);
    posix_spawnattr_destroy(&at);
    posix_spawn_file_actions_destroy(&fa);
    free(env);
    return rc;
}

/* The same file at 10 or above, closed on exec. */
static int rs_enc_high(int fd) {
    if (fd < 0) return -1;
    int n = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    close(fd);
    return n;
}

static bool rs_enc_pipe(int p[2]) {
    if (pipe(p) != 0) { p[0] = p[1] = -1; return false; }
    p[0] = rs_enc_high(p[0]);
    p[1] = rs_enc_high(p[1]);
    return p[0] >= 0 && p[1] >= 0;
}

static void rs_enc_close_fd(int *fd) {
    if (*fd >= 0) close(*fd);
    *fd = -1;
}

/* The H.264 encoder this ffmpeg has, else its MPEG-4 one; nullptr with the reason. */
static const char *rs_enc_pick(const char *hide, char *why, size_t cap) {
    int p[2];
    pid_t pid = 0;
    char *argv[] = { "ffmpeg", "-nostdin", "-hide_banner", "-v", "error", "-encoders", nullptr };
    if (!rs_enc_pipe(p)) {
        snprintf(why, cap, "no pipe: %s", strerror(errno));
        rs_enc_close_fd(&p[0]);
        rs_enc_close_fd(&p[1]);
        return nullptr;
    }
    int rc = rs_enc_spawn(argv, hide, (const int[4]){ -1, p[1], -1, -1 }, &pid);
    rs_enc_close_fd(&p[1]);
    FILE *f = rc == 0 ? fdopen(p[0], "r") : nullptr;
    if (f == nullptr) rs_enc_close_fd(&p[0]);
    if (rc != 0) {
        if (rc == ENOENT) snprintf(why, cap, "recording needs the ffmpeg program, which is not installed (Debian, Ubuntu: apt install ffmpeg)");
        else snprintf(why, cap, "ffmpeg did not start: %s", strerror(rc));
        return nullptr;
    }
    static const char *const k_names[] = { "libx264", "libopenh264", "mpeg4" };
    size_t best = 3u;
    bool aac = false;
    char line[512], name[64];
    while (f != nullptr && fgets(line, sizeof(line), f) != nullptr) {
        if (sscanf(line, " %*s %63s", name) != 1) continue;
        for (size_t i = 0u; i < best; ++i) {
            if (strcmp(name, k_names[i]) == 0) best = i;
        }
        if (strcmp(name, "aac") == 0) aac = true;
    }
    if (f != nullptr) fclose(f);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    if (best == 3u || !aac) {
        snprintf(why, cap, "this ffmpeg has no H.264 or MPEG-4 encoder, or no AAC encoder");
        return nullptr;
    }
    return k_names[best];
}

rs_cli_enc_t *rs_cli_enc_open(const rs_cli_enc_opts_t *o, char *why, size_t cap) {
    /* A pipe to an ffmpeg that has ended gives EPIPE to this thread, no signal to the program. */
    sigset_t sp;
    sigemptyset(&sp);
    sigaddset(&sp, SIGPIPE);
    (void)pthread_sigmask(SIG_BLOCK, &sp, nullptr);

    const char *codec = rs_enc_pick(o->hide_env, why, cap);
    if (codec == nullptr) return nullptr;
    rs_cli_enc_t *e = calloc(1u, sizeof(*e));
    size_t nfile = strlen(o->path) + 6u;
    char *file = malloc(nfile);
    if (e == nullptr || file == nullptr) {
        free(e);
        free(file);
        snprintf(why, cap, "out of memory");
        return nullptr;
    }
    snprintf(file, nfile, "file:%s", o->path);   /* never an option or another protocol */
    e->codec = codec;
    e->fd_v = e->fd_a = -1;
    pthread_mutex_init(&e->mx, nullptr);

    char size[32], fps[16], rate[16];
    snprintf(size, sizeof(size), "%ux%u", (unsigned)o->w, (unsigned)o->h);
    snprintf(fps, sizeof(fps), "%u", (unsigned)o->fps);
    snprintf(rate, sizeof(rate), "%u", (unsigned)o->rate);
    char *argv[128];
    size_t n = 0u;
#define ARG(...) do { char *a_[] = { __VA_ARGS__ }; for (size_t i_ = 0u; i_ < sizeof(a_) / sizeof(a_[0]); ++i_, ++n) { if (n < sizeof(argv) / sizeof(argv[0])) argv[n] = a_[i_]; } } while (0)
    ARG("ffmpeg", "-nostdin", "-hide_banner", "-v", "error", "-y");
    /* The formats are given: without this ffmpeg first listens to seconds of sound and reads no picture. */
    ARG("-probesize", "32", "-analyzeduration", "0");
    ARG("-f", "rawvideo", "-pix_fmt", "nv12", "-video_size", size, "-framerate", fps, "-color_range", "tv", "-colorspace", "bt709", "-i", "pipe:0");
    if (o->rate != 0u) ARG("-probesize", "32", "-analyzeduration", "0", "-f", "s16le", "-ar", rate, "-ac", "2", "-i", "pipe:3");
    ARG("-map", "0:v", "-c:v", (char *)codec, "-pix_fmt", "yuv420p");
    if (strcmp(codec, "libx264") == 0) ARG("-preset", "veryfast", "-crf", "20");
    else if (strcmp(codec, "mpeg4") == 0) ARG("-q:v", "3");
    else ARG("-b:v", "6M");
    ARG("-color_range", "tv", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709");
    if (o->rate != 0u) ARG("-map", "1:a", "-c:a", "aac", "-b:a", "160k");
    ARG("-movflags", "+faststart", "-f", "mp4", file);
#undef ARG
    bool fits = n < sizeof(argv) / sizeof(argv[0]);
    if (fits) argv[n] = nullptr;

    int v[2] = { -1, -1 }, a[2] = { -1, -1 };
    e->err = tmpfile();
    int err_fd = e->err != nullptr ? fcntl(fileno(e->err), F_DUPFD_CLOEXEC, 10) : -1;
    int rc = rs_enc_pipe(v) && (o->rate == 0u || rs_enc_pipe(a)) ? 0 : errno;
    if (rc == 0 && !fits) rc = E2BIG;
    if (rc == 0) rc = rs_enc_spawn(argv, o->hide_env, (const int[4]){ v[0], -1, err_fd, a[0] }, &e->pid);
    rs_enc_close_fd(&err_fd);
    rs_enc_close_fd(&v[0]);
    rs_enc_close_fd(&a[0]);
    free(file);
    e->fd_v = v[1];
    e->fd_a = a[1];
    if (rc != 0) {
        e->pid = 0;
        snprintf(why, cap, "ffmpeg did not start: %s", strerror(rc));
        rs_cli_enc_end(e, true);
        rs_cli_enc_end(e, false);
        rs_cli_enc_free(e);
        return nullptr;
    }
    return e;
}

const char *rs_cli_enc_codec(const rs_cli_enc_t *e) { return e->codec; }

static bool rs_enc_write(int fd, const uint8_t *p, size_t n) {
    while (n > 0u) {
        ssize_t r = write(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        p += r;
        n -= (size_t)r;
    }
    return true;
}

bool rs_cli_enc_video(rs_cli_enc_t *e, const uint8_t *nv12, size_t size) { return rs_enc_write(e->fd_v, nv12, size); }

bool rs_cli_enc_audio(rs_cli_enc_t *e, const uint8_t *pcm, size_t size) {
    static _Thread_local bool blocked;   /* the sound comes from a thread of its own */
    if (!blocked) {
        sigset_t sp;
        sigemptyset(&sp);
        sigaddset(&sp, SIGPIPE);
        (void)pthread_sigmask(SIG_BLOCK, &sp, nullptr);
        blocked = true;
    }
    return rs_enc_write(e->fd_a, pcm, size);
}

void rs_cli_enc_end(rs_cli_enc_t *e, bool video) { rs_enc_close_fd(video ? &e->fd_v : &e->fd_a); }

void rs_cli_enc_abort(rs_cli_enc_t *e) {
    pthread_mutex_lock(&e->mx);
    if (e->pid > 0) (void)kill(e->pid, SIGKILL);
    pthread_mutex_unlock(&e->mx);
}

bool rs_cli_enc_close(rs_cli_enc_t *e, char *why, size_t cap) {
    /* Wait first and reap under the lock: rs_cli_enc_abort must not meet another process's number. */
    siginfo_t si;
    while (waitid(P_PID, (id_t)e->pid, &si, WEXITED | WNOWAIT) != 0 && errno == EINTR) {}
    int st = 0;
    pthread_mutex_lock(&e->mx);
    pid_t got;
    while ((got = waitpid(e->pid, &st, 0)) < 0 && errno == EINTR) {}
    e->pid = 0;
    pthread_mutex_unlock(&e->mx);
    if (got > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) return true;
    char line[200] = "", last[200] = "";
    if (e->err != nullptr) {
        rewind(e->err);
        while (last[0] == '\0' && fgets(line, sizeof(line), e->err) != nullptr) {   /* the first one is the cause */
            line[strcspn(line, "\r\n")] = '\0';
            if (line[0] != '\0') memcpy(last, line, sizeof(last));
        }
    }
    if (last[0] != '\0') snprintf(why, cap, "ffmpeg: %s", last);
    else if (got > 0 && WIFSIGNALED(st)) snprintf(why, cap, "ffmpeg was ended by signal %d", WTERMSIG(st));
    else snprintf(why, cap, "ffmpeg failed");
    return false;
}

void rs_cli_enc_free(rs_cli_enc_t *e) {
    if (e == nullptr) return;
    if (e->err != nullptr) fclose(e->err);
    pthread_mutex_destroy(&e->mx);
    free(e);
}

#endif /* !_WIN32 */
