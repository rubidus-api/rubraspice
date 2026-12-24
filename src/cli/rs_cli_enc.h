/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CLI_ENC_H
#define RUBRASPICE_CLI_ENC_H

/* The encoder behind a recording (R6.7): NV12 pictures at a constant rate and 16-bit stereo sound
 * into an MP4 file. Linux: the system's ffmpeg program (D22). Windows: Media Foundation. Every
 * call may block; none is made from the thread that runs the session. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *path;       /* UTF-8 */
    uint32_t    w, h, fps;
    uint32_t    rate;       /* of the sound; 0: no sound */
    const char *hide_env;   /* an environment variable the encoder's process must not get, or nullptr */
} rs_cli_enc_opts_t;

typedef struct rs_cli_enc rs_cli_enc_t;

/* Pictures and sound may be written from two threads; false: from one, in the order of their time. */
extern const bool rs_cli_enc_two_threads;

rs_cli_enc_t *rs_cli_enc_open(const rs_cli_enc_opts_t *o, char *why, size_t cap);
const char *rs_cli_enc_codec(const rs_cli_enc_t *e);
bool rs_cli_enc_video(rs_cli_enc_t *e, const uint8_t *nv12, size_t size);
bool rs_cli_enc_audio(rs_cli_enc_t *e, const uint8_t *pcm, size_t size);
/* No more pictures (video) or sound comes. */
void rs_cli_enc_end(rs_cli_enc_t *e, bool video);
/* From any thread: makes a call that hangs return soon; the file is lost. */
void rs_cli_enc_abort(rs_cli_enc_t *e);
/* Writes the end of the file. False: the file is not good, with the reason. Then rs_cli_enc_free. */
bool rs_cli_enc_close(rs_cli_enc_t *e, char *why, size_t cap);
void rs_cli_enc_free(rs_cli_enc_t *e);

#endif /* RUBRASPICE_CLI_ENC_H */
