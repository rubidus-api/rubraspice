/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CLI_OS_H
#define RUBRASPICE_CLI_OS_H

/* What the runner needs from the system: standard streams, the password prompt and file, and the JPEG
 * and video decoders (Linux: the system's FFmpeg, D19; Windows: WIC and Media Foundation, D2). */

#include "rs_display.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Once at the start and at the end of the program. On Windows, a console shows UTF-8 in between. */
void rs_cli_os_begin(void);
void rs_cli_os_end(void);

/* Waits up to wait_ms for standard input. Returns the bytes read, 0 for none yet, -1 at its end. */
int rs_cli_os_stdin(char *buf, size_t cap, uint32_t wait_ms);

bool rs_cli_os_fd_ok(int fd);
/* Opens the password file for reading, warning when other users can read it; -1: not opened. */
int rs_cli_os_open_secret(const char *path);
/* Asks on the terminal, without showing what is typed. */
bool rs_cli_os_ask_password(char *pw, size_t cap, char *why, size_t why_cap);
/* The size of an open regular file; false for anything else. */
bool rs_cli_os_file_size(FILE *f, uint64_t *size);

typedef struct rs_cli_dec rs_cli_dec_t;

/* nullptr when there are none, with the reason in `why`. */
rs_cli_dec_t *rs_cli_dec_open(char *why, size_t why_cap);
void rs_cli_dec_close(rs_cli_dec_t *d);
uint32_t rs_cli_dec_video_mask(const rs_cli_dec_t *d);
const char *rs_cli_dec_text(const rs_cli_dec_t *d);
/* Points the display's callbacks at the decoders, which must outlive it. */
void rs_cli_dec_attach(void *d, rs_display_state_t *disp);

#endif /* RUBRASPICE_CLI_OS_H */
