/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_DISPLAY_INTERNAL_H
#define RUBRASPICE_DISPLAY_INTERNAL_H

#include "rs_display.h"

typedef struct {
    rs_spice_rect_t rects[RS_DISPLAY_MAX_CLIP_RECTS];
    size_t          count;
    bool            has_clip;
} rs_clip_list_t;

typedef struct {
    uint32_t        surface_id;
    rs_spice_rect_t box;
    rs_clip_list_t  clip;
} rs_display_base_t;

/* rs_display.c surface helpers */
void rs_mark_dirty(rs_display_state_t *st, const rs_surface_t *dst, rs_spice_rect_t r);
rs_surface_t *rs_find_surface_mut(rs_display_state_t *st, uint32_t id);

/* rs_display_cache.c */
void rs_cache_init_buckets(rs_pixmap_cache_t *c);
void rs_cache_clear(rs_display_state_t *st);
void rs_cache_remove(rs_display_state_t *st, uint64_t id);
rs_pixmap_entry_t *rs_cache_find_mut(rs_display_state_t *st, uint64_t id);
void rs_cache_put(
    rs_display_state_t *st,
    uint64_t id,
    uint32_t w,
    uint32_t h,
    const uint8_t *bgra,
    size_t size);

/* rs_display_draw.c */
rs_spice_rect_t rs_read_rect(const uint8_t *p);
rs_spice_rect_t rs_intersect_rect(rs_spice_rect_t a, rs_spice_rect_t b);
proven_err_t rs_parse_clip(proven_mem_view_t msg, size_t *io_pos, rs_clip_list_t *out_clip);
proven_err_t rs_parse_display_base(
    proven_mem_view_t msg,
    size_t *io_pos,
    rs_display_base_t *out);
void rs_fill_rect_clipped(
    rs_display_state_t *st,
    rs_surface_t *dst,
    rs_spice_rect_t box,
    const rs_clip_list_t *clip,
    uint32_t color,
    uint16_t rop);
void rs_blit_clipped(
    rs_display_state_t *st,
    rs_surface_t *dst,
    rs_spice_rect_t box,
    const rs_clip_list_t *clip,
    const uint8_t *src_bgra,
    uint32_t src_w,
    uint32_t src_h,
    rs_spice_rect_t src_area,
    uint16_t rop,
    bool alpha_blend,
    uint8_t global_alpha,
    bool has_colorkey,
    uint32_t transparent_rgb);
proven_err_t rs_decode_spice_image(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    size_t img_off,
    uint8_t **out_pixels,
    size_t *out_size,
    uint32_t *out_w,
    uint32_t *out_h,
    bool *out_owned);
proven_err_t rs_handle_draw_copy_like(
    rs_display_state_t *st,
    proven_mem_view_t msg,
    bool has_brush);
proven_err_t rs_handle_draw_alpha_blend(rs_display_state_t *st, proven_mem_view_t msg);
proven_err_t rs_handle_draw_transparent(rs_display_state_t *st, proven_mem_view_t msg);
proven_err_t rs_handle_draw_fill(rs_display_state_t *st, proven_mem_view_t msg);
proven_err_t rs_handle_copy_bits(rs_display_state_t *st, proven_mem_view_t msg);

/* rs_display_stream.c */
proven_err_t rs_handle_stream_create(rs_display_state_t *st, proven_mem_view_t msg);
proven_err_t rs_handle_stream_data(rs_display_state_t *st, proven_mem_view_t msg, bool sized);

#endif /* RUBRASPICE_DISPLAY_INTERNAL_H */
