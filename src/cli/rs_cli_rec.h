/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CLI_REC_H
#define RUBRASPICE_CLI_REC_H

/* A screen recording that runs beside the script (R6.7). The caller's thread only converts a picture
 * and queues it; other threads feed the encoder, so a slow one makes the recording repeat pictures
 * (`late`), never the session wait. The caller gives the time, in ms since the start. */

#include "rs_cli_enc.h"

typedef struct rs_cli_rec rs_cli_rec_t;

typedef struct {
    uint64_t frames;    /* pictures in the file */
    uint64_t late;      /* of these, repeated because no new one was taken in time */
    uint32_t w, h, fps, rate;
    char     codec[48];
} rs_cli_rec_info_t;

rs_cli_rec_t *rs_cli_rec_start(const rs_cli_enc_opts_t *o, char *why, size_t cap);

/* The region's current pixels (BGRX, the region starting at x, y); nullptr: none now, the last picture stays. */
void rs_cli_rec_picture(rs_cli_rec_t *r, uint64_t ms, const uint8_t *bgrx, size_t stride, uint32_t x, uint32_t y);
/* Samples that just came, 16-bit little-endian, 1 or 2 channels. */
void rs_cli_rec_sound(rs_cli_rec_t *r, uint64_t ms, const uint8_t *pcm, size_t size, uint32_t channels, uint32_t rate);
/* The guest stopped playing: what comes next belongs to its own time. */
void rs_cli_rec_sound_stopped(rs_cli_rec_t *r);

/* The recording ends here. The rest is encoded in the background. */
void rs_cli_rec_finish(rs_cli_rec_t *r);
bool rs_cli_rec_done(rs_cli_rec_t *r);
/* The encoder gave up (rs_cli_rec_free says why). */
bool rs_cli_rec_failed(rs_cli_rec_t *r);
void rs_cli_rec_info(rs_cli_rec_t *r, rs_cli_rec_info_t *out);
/* Finishes if need be and waits; `give_up` drops what is not encoded yet. False: the file is not good. */
bool rs_cli_rec_free(rs_cli_rec_t *r, bool give_up, char *why, size_t cap);

#endif /* RUBRASPICE_CLI_REC_H */
