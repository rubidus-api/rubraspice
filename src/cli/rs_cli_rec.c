/* SPDX-License-Identifier: MIT */
#include "rs_cli_rec.h"

#include "rs_rec.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    RS_REC_QUEUE_PICTURES = 64u * 1024u * 1024u,   /* bytes of pictures waiting for the encoder ... */
    RS_REC_QUEUE_MIN = 3u,                         /* ... but at least this many of them */
    RS_REC_QUEUE_SOUND = 16u * 1024u * 1024u,      /* over a minute of sound: the encoder has stopped */
    RS_REC_SILENCE = 64u * 1024u,
};

typedef struct rs_rec_item {
    struct rs_rec_item *next;
    uint64_t count;            /* how many times: a picture, or a block of silence */
    size_t   size;
    bool     video;
    uint8_t  data[];
} rs_rec_item_t;

typedef struct {
    rs_cli_rec_t  *r;
    pthread_t      thread;
    bool           started;
    rs_rec_item_t *head, *tail;
} rs_rec_lane_t;

struct rs_cli_rec {
    rs_cli_enc_opts_t opts;
    pthread_mutex_t mx;
    pthread_cond_t  wake;
    rs_rec_lane_t   lane[2];       /* pictures, sound; or both in the first */
    unsigned        alive;
    size_t          queued_v, queued_a, limit_v;
    bool            opened, open_ok, finishing, done, failed, close_ok;
    char            why[256];
    rs_cli_enc_t   *enc;
    char            codec[48];
    /* only the caller's thread */
    size_t          pic_size;
    uint8_t        *last;          /* the newest picture */
    bool            have_last;
    uint64_t        frames, late, owed;
    rs_rec_sound_t  snd;
};

static void rs_rec_fail(rs_cli_rec_t *r, const char *why) {   /* locked */
    if (!r->failed && why[0] != '\0') snprintf(r->why, sizeof(r->why), "%s", why);
    r->failed = true;
}

static bool rs_rec_write(rs_cli_rec_t *r, const rs_rec_item_t *it) {
    for (uint64_t i = 0u; i < it->count; ++i) {
        if (!(it->video ? rs_cli_enc_video : rs_cli_enc_audio)(r->enc, it->data, it->size)) return false;
    }
    return true;
}

static void *rs_rec_thread(void *arg) {
    rs_rec_lane_t *l = arg;
    rs_cli_rec_t *r = l->r;
    if (l == &r->lane[0]) {   /* the encoder belongs to this thread: Media Foundation wants COM there */
        char why[256] = "";
        rs_cli_enc_t *e = rs_cli_enc_open(&r->opts, why, sizeof(why));
        pthread_mutex_lock(&r->mx);
        r->enc = e;
        r->opened = true;
        r->open_ok = e != nullptr;
        if (e == nullptr) rs_rec_fail(r, why);
        else snprintf(r->codec, sizeof(r->codec), "%s", rs_cli_enc_codec(e));
        pthread_cond_broadcast(&r->wake);
        pthread_mutex_unlock(&r->mx);
        if (e == nullptr) return nullptr;
    }
    pthread_mutex_lock(&r->mx);
    for (;;) {
        while (l->head == nullptr && !r->finishing) pthread_cond_wait(&r->wake, &r->mx);
        rs_rec_item_t *it = l->head;
        if (it == nullptr) break;
        l->head = it->next;
        if (l->head == nullptr) l->tail = nullptr;
        bool skip = r->failed;
        pthread_mutex_unlock(&r->mx);
        bool ok = skip || rs_rec_write(r, it);
        pthread_mutex_lock(&r->mx);
        if (!ok) rs_rec_fail(r, "");   /* closing the encoder tells why */
        if (it->video) r->queued_v -= it->size;
        else r->queued_a -= it->size;
        free(it);
    }
    pthread_mutex_unlock(&r->mx);
    if (l == &r->lane[0]) rs_cli_enc_end(r->enc, true);
    if (l == &r->lane[1] || !rs_cli_enc_two_threads) rs_cli_enc_end(r->enc, false);

    if (l == &r->lane[0]) {   /* the thread that opened it closes it, after the other */
        pthread_mutex_lock(&r->mx);
        while (r->alive > 1u) pthread_cond_wait(&r->wake, &r->mx);
        rs_cli_enc_t *e = r->enc;
        pthread_mutex_unlock(&r->mx);
        char why[256] = "";
        bool ok = rs_cli_enc_close(e, why, sizeof(why));
        pthread_mutex_lock(&r->mx);
        r->enc = nullptr;
        r->close_ok = ok;
        if (!ok && r->why[0] == '\0') snprintf(r->why, sizeof(r->why), "%s", why);
        if (!ok) r->failed = true;
        r->done = true;
        rs_cli_enc_free(e);   /* locked: rs_cli_enc_abort may not meet a freed one */
    } else {
        pthread_mutex_lock(&r->mx);
    }
    --r->alive;
    pthread_cond_broadcast(&r->wake);
    pthread_mutex_unlock(&r->mx);
    return nullptr;
}

static void rs_rec_destroy(rs_cli_rec_t *r) {
    for (size_t i = 0u; i < 2u; ++i) {
        while (r->lane[i].head != nullptr) {
            rs_rec_item_t *it = r->lane[i].head;
            r->lane[i].head = it->next;
            free(it);
        }
    }
    pthread_cond_destroy(&r->wake);
    pthread_mutex_destroy(&r->mx);
    free(r->last);
    free(r);
}

rs_cli_rec_t *rs_cli_rec_start(const rs_cli_enc_opts_t *o, char *why, size_t cap) {
    size_t size = rs_rec_nv12_size(o->w, o->h);
    if (size == 0u) { snprintf(why, cap, "a picture of %ux%u cannot be recorded", (unsigned)o->w, (unsigned)o->h); return nullptr; }
    rs_cli_rec_t *r = calloc(1u, sizeof(*r));
    if (r == nullptr || (r->last = malloc(size)) == nullptr) {
        free(r);
        snprintf(why, cap, "out of memory");
        return nullptr;
    }
    r->opts = *o;
    r->pic_size = size;
    r->limit_v = size * RS_REC_QUEUE_MIN > RS_REC_QUEUE_PICTURES ? size * RS_REC_QUEUE_MIN : RS_REC_QUEUE_PICTURES;
    if (r->limit_v / size > o->fps * 2u) r->limit_v = size * o->fps * 2u;
    r->snd.rate = o->rate;
    pthread_mutex_init(&r->mx, nullptr);
    pthread_cond_init(&r->wake, nullptr);
    r->lane[0].r = r->lane[1].r = r;
    r->alive = 1u;
    if (pthread_create(&r->lane[0].thread, nullptr, rs_rec_thread, &r->lane[0]) != 0) {
        snprintf(why, cap, "no thread for the encoder");
        rs_rec_destroy(r);
        return nullptr;
    }
    r->lane[0].started = true;
    pthread_mutex_lock(&r->mx);
    while (!r->opened) pthread_cond_wait(&r->wake, &r->mx);
    bool ok = r->open_ok;
    if (ok && o->rate != 0u && rs_cli_enc_two_threads) {
        ++r->alive;
        r->lane[1].started = pthread_create(&r->lane[1].thread, nullptr, rs_rec_thread, &r->lane[1]) == 0;
        if (!r->lane[1].started) {
            --r->alive;
            rs_rec_fail(r, "no thread for the encoder");
            r->finishing = true;
            pthread_cond_broadcast(&r->wake);
            ok = false;
        }
    }
    pthread_mutex_unlock(&r->mx);
    if (!ok) {
        pthread_join(r->lane[0].thread, nullptr);
        snprintf(why, cap, "%s", r->why);
        rs_rec_destroy(r);
        return nullptr;
    }
    return r;
}

/* Takes the item over. */
static void rs_rec_push(rs_cli_rec_t *r, rs_rec_item_t *it) {
    rs_rec_lane_t *l = &r->lane[!it->video && rs_cli_enc_two_threads ? 1 : 0];
    pthread_mutex_lock(&r->mx);
    if (!it->video && r->queued_a + it->size > RS_REC_QUEUE_SOUND) rs_rec_fail(r, "the encoder stopped taking data");
    if (r->failed) {
        pthread_mutex_unlock(&r->mx);
        free(it);
        return;
    }
    if (it->video) r->queued_v += it->size;
    else r->queued_a += it->size;
    if (l->tail != nullptr) l->tail->next = it;
    else l->head = it;
    l->tail = it;
    pthread_cond_broadcast(&r->wake);
    pthread_mutex_unlock(&r->mx);
}

static rs_rec_item_t *rs_rec_item(rs_cli_rec_t *r, bool video, size_t size) {
    rs_rec_item_t *it = malloc(sizeof(*it) + size);
    if (it == nullptr) {
        pthread_mutex_lock(&r->mx);
        rs_rec_fail(r, "out of memory");
        pthread_mutex_unlock(&r->mx);
        return nullptr;
    }
    *it = (rs_rec_item_t){ .count = 1u, .size = size, .video = video };
    return it;
}

static void rs_rec_push_silence(rs_cli_rec_t *r, uint64_t frames) {
    /* Whole blocks as one item: a long gap (a suspended computer) takes no more of the queue. */
    const uint64_t bytes = frames * RS_REC_CHANNELS * 2u;
    const uint64_t part[2][2] = { { RS_REC_SILENCE, bytes / RS_REC_SILENCE }, { bytes % RS_REC_SILENCE, 1u } };
    for (size_t i = 0u; i < 2u; ++i) {
        if (part[i][0] == 0u || part[i][1] == 0u) continue;
        rs_rec_item_t *it = rs_rec_item(r, false, (size_t)part[i][0]);
        if (it == nullptr) return;
        memset(it->data, 0, it->size);
        it->count = part[i][1];
        rs_rec_push(r, it);
    }
}

static void rs_rec_push_last(rs_cli_rec_t *r, uint64_t count) {
    rs_rec_item_t *it = rs_rec_item(r, true, r->pic_size);
    if (it == nullptr) return;
    memcpy(it->data, r->last, r->pic_size);
    it->count = count;
    rs_rec_push(r, it);
    r->frames += count;
    r->late += count - 1u;
    r->owed = 0u;
}

void rs_cli_rec_picture(rs_cli_rec_t *r, uint64_t ms, const uint8_t *bgrx, size_t stride, uint32_t x, uint32_t y) {
    if (r->finishing) return;
    if (r->opts.rate != 0u) rs_rec_push_silence(r, rs_rec_sound_pad(&r->snd, ms * r->opts.rate / 1000u));
    uint64_t due = rs_rec_due(r->opts.fps, ms, r->frames);
    if (due == 0u) return;
    r->owed = due;
    pthread_mutex_lock(&r->mx);
    bool full = r->failed || r->queued_v + r->pic_size > r->limit_v;
    pthread_mutex_unlock(&r->mx);
    if (full) return;   /* the next picture that fits stands for these too */
    if (bgrx != nullptr) {
        rs_rec_nv12(bgrx, stride, x, y, r->opts.w, r->opts.h, r->last);
        r->have_last = true;
    }
    if (r->have_last) rs_rec_push_last(r, due);
}

void rs_cli_rec_sound(rs_cli_rec_t *r, uint64_t ms, const uint8_t *pcm, size_t size, uint32_t channels, uint32_t rate) {
    if (r->finishing || r->opts.rate == 0u || channels == 0u || channels > RS_REC_CHANNELS || rate == 0u) return;
    uint64_t now = ms * r->opts.rate / 1000u;
    rs_rec_push_silence(r, rs_rec_sound_gap(&r->snd, now));
    size_t frames = size / (channels * 2u);
    if (frames == 0u || rs_rec_sound_ahead(&r->snd, now)) return;
    rs_rec_item_t *it = rs_rec_item(r, false, rs_rec_sound_cap(&r->snd, frames, rate) * RS_REC_CHANNELS * 2u);
    if (it == nullptr) return;
    it->size = rs_rec_sound_convert(&r->snd, pcm, frames, channels, rate, it->data) * RS_REC_CHANNELS * 2u;
    if (it->size > 0u) rs_rec_push(r, it);
    else free(it);
}

void rs_cli_rec_sound_stopped(rs_cli_rec_t *r) { r->snd.running = false; }

void rs_cli_rec_finish(rs_cli_rec_t *r) {
    if (r->finishing) return;
    if (r->owed > 0u && r->have_last) rs_rec_push_last(r, r->owed);   /* also into a full queue: the length counts */
    if (r->opts.rate != 0u) {
        uint64_t end = r->frames * r->opts.rate / r->opts.fps;
        if (end > r->snd.written) rs_rec_push_silence(r, end - r->snd.written);
    }
    pthread_mutex_lock(&r->mx);
    r->finishing = true;
    pthread_cond_broadcast(&r->wake);
    pthread_mutex_unlock(&r->mx);
}

bool rs_cli_rec_done(rs_cli_rec_t *r) {
    pthread_mutex_lock(&r->mx);
    bool d = r->done;
    pthread_mutex_unlock(&r->mx);
    return d;
}

bool rs_cli_rec_failed(rs_cli_rec_t *r) {
    pthread_mutex_lock(&r->mx);
    bool f = r->failed;
    pthread_mutex_unlock(&r->mx);
    return f;
}

void rs_cli_rec_info(rs_cli_rec_t *r, rs_cli_rec_info_t *out) {
    *out = (rs_cli_rec_info_t){ .frames = r->frames, .late = r->late, .w = r->opts.w, .h = r->opts.h,
                                .fps = r->opts.fps, .rate = r->opts.rate };
    memcpy(out->codec, r->codec, sizeof(out->codec));   /* written once, before rs_cli_rec_start returned */
}

bool rs_cli_rec_free(rs_cli_rec_t *r, bool give_up, char *why, size_t cap) {
    rs_cli_rec_finish(r);
    if (give_up) {
        pthread_mutex_lock(&r->mx);
        if (!r->done) {
            rs_rec_fail(r, "the encoder was not done in time");
            if (r->enc != nullptr) rs_cli_enc_abort(r->enc);
        }
        pthread_mutex_unlock(&r->mx);
    }
    for (size_t i = 0u; i < 2u; ++i) {
        if (r->lane[i].started) pthread_join(r->lane[i].thread, nullptr);
    }
    bool ok = r->close_ok && !r->failed;
    if (!ok) snprintf(why, cap, "%s", r->why[0] != '\0' ? r->why : "the encoder failed");
    rs_rec_destroy(r);
    return ok;
}
