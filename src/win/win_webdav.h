/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_WEBDAV_H
#define RUBRASPICE_WIN_WEBDAV_H

#ifdef _WIN32

#include "rs_webdav.h"

#include <stdbool.h>

typedef struct rs_win_webdav_fs rs_win_webdav_fs_t;

bool rs_win_webdav_fs_open(
    const char *share_dir_utf8,
    rs_win_webdav_fs_t **out_ctx,
    rs_webdav_fs_t *out_vtable);

void rs_win_webdav_fs_close(rs_win_webdav_fs_t *ctx);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_WEBDAV_H */
