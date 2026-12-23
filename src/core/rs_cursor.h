/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CURSOR_H
#define RUBRASPICE_CURSOR_H

#include "proven/allocator.h"
#include "proven/types.h"
#include "rs_spice_proto.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_CURSOR_MAX_DIM = 256u,
    /* spice-server counts 256 cursors per client, of any size, and drops the least recently used one
     * with INVAL_ONE. Room for more than that, also at the largest size, so ours never drops first. */
    RS_CURSOR_CACHE_SLOTS = 512u,
    RS_CURSOR_CACHE_MAX_BYTES = (80u * 1024u * 1024u),
};

typedef struct {
    uint64_t unique;
    uint16_t width;
    uint16_t height;
    uint16_t hot_x;
    uint16_t hot_y;
    uint8_t *bgra;
    size_t   bgra_size;
    uint64_t last_use;    /* cache entries only */
} rs_cursor_image_t;

typedef struct {
    proven_allocator_t alloc;
    bool               visible;
    int16_t            x;
    int16_t            y;
    uint16_t           trail_length;
    uint16_t           trail_frequency;
    uint64_t           generation;
    bool               has_image;
    rs_cursor_image_t  current;
    rs_cursor_image_t  cache[RS_CURSOR_CACHE_SLOTS];
    size_t             cache_bytes;
    uint64_t           cache_clock;
} rs_cursor_state_t;

void rs_cursor_init(rs_cursor_state_t *st, proven_allocator_t alloc);
void rs_cursor_destroy(rs_cursor_state_t *st);
void rs_cursor_reset(rs_cursor_state_t *st);

proven_err_t rs_cursor_handle_msg(
    rs_cursor_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body);

#endif /* RUBRASPICE_CURSOR_H */
