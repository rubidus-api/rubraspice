/* SPDX-License-Identifier: MIT */
#include "test_p4.h"

#include "proven.h"
#include "rs_audio.h"
#include "rs_cursor.h"
#include "rs_display.h"
#include "rs_inputs.h"
#include "rs_profiles.h"
#include "rs_settings.h"
#include "rs_smartcard.h"
#include "rs_spice_conn.h"
#include "rs_spice_proto.h"
#include "rs_usbredir.h"
#include "rs_vdagent.h"
#include "rs_webdav.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

#define P4_ASSERT(expr)                                                            \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static const uint8_t k_p4_spki_der[162] = {
    0x30, 0x81, 0x9f, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01,
    0x05, 0x00, 0x03, 0x81, 0x8d, 0x00, 0x30, 0x81, 0x89, 0x02, 0x81, 0x81, 0x00, 0xcb, 0xd1, 0x7c,
    0xc4, 0xfe, 0x94, 0xe3, 0x6c, 0xaf, 0xa4, 0xcf, 0x2b, 0xc0, 0xf6, 0xe6, 0x78, 0x57, 0x20, 0xa2,
    0xb8, 0xe2, 0xaa, 0xa0, 0x8c, 0x94, 0x2f, 0x48, 0x21, 0x92, 0xac, 0x55, 0x2e, 0x67, 0x56, 0xcd,
    0xba, 0x17, 0xcf, 0xb1, 0x64, 0x32, 0x97, 0x21, 0x37, 0xa2, 0x6a, 0x4b, 0xdc, 0x54, 0x6d, 0xa0,
    0x49, 0x01, 0x38, 0x1e, 0x82, 0xaf, 0xc2, 0xa3, 0xc5, 0xd9, 0x9d, 0xac, 0xd8, 0xa5, 0x97, 0x8b,
    0x36, 0xd5, 0x41, 0xe7, 0x54, 0x69, 0x12, 0x9b, 0x91, 0x41, 0xd7, 0xe3, 0x79, 0x05, 0x3d, 0xfb,
    0x2f, 0x0b, 0x4f, 0x4a, 0x10, 0xf3, 0x95, 0x9c, 0xe7, 0xdd, 0x6d, 0x7a, 0x58, 0x06, 0x6a, 0x35,
    0xde, 0xfe, 0x2d, 0x45, 0xb3, 0x9c, 0x64, 0xef, 0xda, 0x25, 0xbb, 0xc7, 0x67, 0xd6, 0xe6, 0x9b,
    0x57, 0x42, 0x31, 0xe9, 0xce, 0xaa, 0xad, 0xb6, 0x74, 0x71, 0x62, 0x51, 0x49, 0x02, 0x03, 0x01,
    0x00, 0x01,
};

static int test_settings_and_config_roundtrip(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_global_settings_t st;
    rs_settings_defaults(&st);
    P4_ASSERT(st.hidpi_sync == RS_HIDPI_SYNC_LOGICAL);
    P4_ASSERT(strcmp(rs_hidpi_sync_name(RS_HIDPI_SYNC_LOGICAL), "logical") == 0);
    P4_ASSERT(strcmp(rs_hidpi_sync_name(RS_HIDPI_SYNC_GUEST_NATIVE), "guest_native") == 0);
    P4_ASSERT(strcmp(rs_hidpi_sync_name(RS_HIDPI_SYNC_CLIENT_ONLY), "client_only") == 0);
    P4_ASSERT(rs_hidpi_sync_parse(PROVEN_LIT("GUEST_NATIVE")) == RS_HIDPI_SYNC_GUEST_NATIVE);
    P4_ASSERT(rs_hidpi_sync_parse(PROVEN_LIT("Client_Only")) == RS_HIDPI_SYNC_CLIENT_ONLY);
    P4_ASSERT(rs_hidpi_sync_parse(PROVEN_LIT("unknown")) == RS_HIDPI_SYNC_LOGICAL);
    st.default_tls = false;
    st.preferred_compression = RS_SPICE_IMAGE_COMPRESSION_AUTO_GLZ;
    st.toolbar_pinned = false;
    st.scale_mode = RS_SCALE_INTEGER;
    st.auto_capture_fullscreen = false;
    st.capture_on_connect = true;
    st.clipboard_mode = RS_CLIP_HOST_TO_GUEST;
    st.file_xfer_enabled = false;
    snprintf(st.download_dir, sizeof(st.download_dir), "downloads_custom");
    st.force_resolution = true;
    st.forced_width = 1600u;
    st.forced_height = 900u;
    st.hidpi_sync = RS_HIDPI_SYNC_CLIENT_ONLY;
    st.renderer = RS_RENDERER_D3D11;
    st.log_auto_open_on_error = true;
    st.log_verbose = true;

    rs_profile_list_t profs;
    rs_profile_list_init(&profs);
    rs_profile_t p = {
        .name = "lab-vm",
        .host = "198.51.100.10",
        .port = 5905u,
        .use_tls = true,
        .ca_path = "ca.pem",
    };
    P4_ASSERT(rs_profile_list_add_or_update(&profs, &p) == PROVEN_OK);

    proven_u8str_t ini = { 0 };
    P4_ASSERT(rs_config_format(&profs, &st, alloc, &ini) == PROVEN_OK);

    /* Ensure legacy rs_profiles_parse skips [settings] cleanly */
    rs_profile_list_t legacy_profs;
    P4_ASSERT(rs_profiles_parse(&legacy_profs, proven_u8str_as_view(&ini)) == PROVEN_OK);
    P4_ASSERT(legacy_profs.count == 1u);
    P4_ASSERT(strcmp(legacy_profs.items[0].name, "lab-vm") == 0);

    rs_profile_list_t out_profs;
    rs_global_settings_t out_st;
    P4_ASSERT(rs_config_parse(&out_profs, &out_st, proven_u8str_as_view(&ini)) == PROVEN_OK);
    P4_ASSERT(out_st.default_tls == false);
    P4_ASSERT(out_st.preferred_compression == RS_SPICE_IMAGE_COMPRESSION_AUTO_GLZ);
    P4_ASSERT(out_st.toolbar_pinned == false);
    P4_ASSERT(out_st.scale_mode == RS_SCALE_INTEGER);
    P4_ASSERT(out_st.auto_capture_fullscreen == false);
    P4_ASSERT(out_st.capture_on_connect == true);
    P4_ASSERT(out_st.clipboard_mode == RS_CLIP_HOST_TO_GUEST);
    P4_ASSERT(out_st.file_xfer_enabled == false);
    P4_ASSERT(strcmp(out_st.download_dir, "downloads_custom") == 0);
    P4_ASSERT(out_st.force_resolution == true);
    P4_ASSERT(out_st.forced_width == 1600u);
    P4_ASSERT(out_st.forced_height == 900u);
    P4_ASSERT(out_st.hidpi_sync == RS_HIDPI_SYNC_CLIENT_ONLY);
    P4_ASSERT(out_st.renderer == RS_RENDERER_D3D11);
    P4_ASSERT(out_st.log_auto_open_on_error == true);
    P4_ASSERT(out_st.log_verbose == true);
    P4_ASSERT(out_profs.count == 1u);
    P4_ASSERT(out_profs.items[0].port == 5905u);
    proven_u8str_destroy(alloc, &ini);

    /* Normalization clamps out-of-range resolution and invalid enum values */
    out_st.scale_mode = (rs_scale_mode_t)99;
    out_st.clipboard_mode = (rs_clipboard_mode_t)99;
    out_st.hidpi_sync = (rs_hidpi_sync_t)99;
    out_st.renderer = (rs_renderer_mode_t)99;
    out_st.forced_width = 100u;
    out_st.forced_height = 99999u;
    rs_settings_normalize(&out_st);
    P4_ASSERT(out_st.scale_mode == RS_SCALE_FIT);
    P4_ASSERT(out_st.renderer == RS_RENDERER_AUTO);
    P4_ASSERT(out_st.clipboard_mode == RS_CLIP_BIDIRECTIONAL);
    P4_ASSERT(out_st.hidpi_sync == RS_HIDPI_SYNC_LOGICAL);
    P4_ASSERT(out_st.forced_width == RS_FORCED_W_MIN);
    P4_ASSERT(out_st.forced_height == RS_FORCED_H_MAX);

    return 0;
}

static int test_scaling_modes_and_mapping(void) {
    /* Fit mode: 16:9 guest (1920x1080) inside 1000x1000 with 40px toolbar */
    rs_viewport_layout_t vp = rs_compute_viewport_layout(
        RS_SCALE_FIT, 1000, 1000, 1920u, 1080u, 40, 0, 0);
    P4_ASSERT(vp.dst_rect.left == 0 && vp.dst_rect.right == 1000);
    P4_ASSERT((vp.dst_rect.bottom - vp.dst_rect.top) == 562);
    P4_ASSERT(vp.src_rect.left == 0 && vp.src_rect.right == 1920);
    P4_ASSERT(!vp.crisp_nearest);

    /* Stretch mode: fills full client area below toolbar */
    vp = rs_compute_viewport_layout(RS_SCALE_STRETCH, 1000, 840, 1280u, 720u, 40, 0, 0);
    P4_ASSERT(vp.dst_rect.left == 0 && vp.dst_rect.top == 40);
    P4_ASSERT(vp.dst_rect.right == 1000 && vp.dst_rect.bottom == 840);
    uint32_t gx = 0u, gy = 0u;
    P4_ASSERT(rs_map_client_to_guest_viewport(500, 440, &vp, 1280u, 720u, &gx, &gy));
    P4_ASSERT(gx == 640u && gy == 360u);

    /* Integer mode: 800x600 guest in 1920x1300 (avail 1260) -> 2x = 1600x1200 centered + crisp */
    vp = rs_compute_viewport_layout(RS_SCALE_INTEGER, 1920, 1300, 800u, 600u, 40, 0, 0);
    P4_ASSERT(vp.integer_scale == 2);
    P4_ASSERT(vp.crisp_nearest);
    P4_ASSERT(vp.dst_rect.left == 160 && vp.dst_rect.right == 1760);
    P4_ASSERT(vp.dst_rect.top == 70 && vp.dst_rect.bottom == 1270);

    /* Integer mode fallback to Fit when guest exceeds client area */
    vp = rs_compute_viewport_layout(RS_SCALE_INTEGER, 1000, 800, 1920u, 1080u, 40, 0, 0);
    P4_ASSERT(vp.integer_scale == 0);
    P4_ASSERT(!vp.crisp_nearest);

    /* 1:1 mode with scrolling */
    vp = rs_compute_viewport_layout(RS_SCALE_ONE_TO_ONE, 800, 640, 1920u, 1080u, 40, 500, 200);
    P4_ASSERT(vp.scroll_max_x == 1120);
    P4_ASSERT(vp.scroll_max_y == 480);
    P4_ASSERT(vp.src_rect.left == 500 && vp.src_rect.right == 1300);
    P4_ASSERT(vp.src_rect.top == 200 && vp.src_rect.bottom == 800);
    P4_ASSERT(vp.dst_rect.left == 0 && vp.dst_rect.top == 40);
    P4_ASSERT(vp.dst_rect.right == 800 && vp.dst_rect.bottom == 640);
    P4_ASSERT(rs_map_client_to_guest_viewport(100, 90, &vp, 1920u, 1080u, &gx, &gy));
    P4_ASSERT(gx == 600u && gy == 250u);

    /* 1:1 mode centered when guest fits */
    vp = rs_compute_viewport_layout(RS_SCALE_ONE_TO_ONE, 1000, 840, 800u, 600u, 40, 999, 999);
    P4_ASSERT(vp.scroll_max_x == 0 && vp.scroll_max_y == 0);
    P4_ASSERT(vp.dst_rect.left == 100 && vp.dst_rect.top == 140);
    P4_ASSERT(!rs_map_client_to_guest_viewport(50, 150, &vp, 800u, 600u, &gx, &gy));

    return 0;
}

/* The toolbar's Size button: 1:1 when the guest fits, else its aspect ratio at the largest size. */
static int test_fit_window_to_guest(void) {
    int32_t w = 0, h = 0;
    P4_ASSERT(rs_fit_window_to_guest(1280u, 720u, 1900, 1000, 28, &w, &h) && w == 1280 && h == 748);   /* fits */
    P4_ASSERT(rs_fit_window_to_guest(1920u, 1080u, 1920, 1108, 28, &w, &h) && w == 1920 && h == 1108); /* exactly */
    P4_ASSERT(rs_fit_window_to_guest(1920u, 1080u, 1600, 1200, 0, &w, &h) && w == 1600 && h == 900);   /* width limits */
    P4_ASSERT(rs_fit_window_to_guest(1920u, 1080u, 1900, 1000, 28, &w, &h) && h == 1000 && w == 1728); /* height: 972 rows */
    P4_ASSERT(rs_fit_window_to_guest(1024u, 768u, 1000, 2000, 0, &w, &h) && w == 1000 && h == 750);
    P4_ASSERT(rs_fit_window_to_guest(1000u, 3u, 333, 900, 0, &w, &h) && w == 333 && h == 1);           /* rounds, never 0 */
    P4_ASSERT(rs_fit_window_to_guest(3u, 1000u, 900, 333, 0, &w, &h) && h == 333 && w == 1);
    P4_ASSERT(!rs_fit_window_to_guest(0u, 720u, 1900, 1000, 28, &w, &h));
    P4_ASSERT(!rs_fit_window_to_guest(1280u, 720u, 1900, 28, 28, &w, &h));                           /* no room */
    P4_ASSERT(!rs_fit_window_to_guest(1280u, 720u, 0, 1000, 0, &w, &h));
    P4_ASSERT(rs_fit_window_to_guest(7680u, 4320u, 640, 400, -5, &w, &h) && w == 640 && h == 360);   /* negative inset = 0 */
    return 0;
}

/* Fit menu, Keep Aspect Ratio: dragging an edge keeps the guest ratio, the far edge stays. */
static int test_keep_aspect_sizing(void) {
    /* 1600x900 guest, 16x39 frame, 28 toolbar. Drag the right edge to 816 wide: client 800 -> 450 rows. */
    int32_t r[4] = { 100, 50, 916, 700 };
    P4_ASSERT(rs_keep_aspect_sizing(r, 2, 1600u, 900u, 16, 39, 28));
    P4_ASSERT(r[0] == 100 && r[1] == 50 && r[2] == 916 && r[3] == 50 + 450 + 39 + 28);
    /* Bottom edge: client height 450 -> width 800; left edge stays. */
    int32_t b[4] = { 100, 50, 300, 50 + 450 + 39 + 28 };
    P4_ASSERT(rs_keep_aspect_sizing(b, 6, 1600u, 900u, 16, 39, 28));
    P4_ASSERT(b[0] == 100 && b[2] == 100 + 816 && b[3] == 50 + 517);
    /* Corners: the side larger for the ratio rules (the window grows); the opposite corner stays. */
    int32_t c[4] = { 0, 0, 1000, 500 };
    P4_ASSERT(rs_keep_aspect_sizing(c, 4, 1000u, 500u, 0, 0, 0));
    P4_ASSERT(c[2] == 1000 && c[3] == 500 && c[0] == 0 && c[1] == 0);   /* already 2:1 */
    int32_t d[4] = { 0, 0, 1000, 300 };
    P4_ASSERT(rs_keep_aspect_sizing(d, 4, 1000u, 500u, 0, 0, 0));
    P4_ASSERT(d[2] == 1000 && d[3] == 300 && d[0] == 0 && d[1] == -200);  /* the wider side rules: 1000x500 */
    int32_t g[4] = { 0, 0, 400, 500 };
    P4_ASSERT(rs_keep_aspect_sizing(g, 8, 1000u, 500u, 0, 0, 0));
    P4_ASSERT(g[0] == 0 && g[1] == 0 && g[2] == 1000 && g[3] == 500);    /* the taller side rules */
    /* Left edge: the right edge stays. */
    int32_t e[4] = { 200, 0, 1000, 10 };
    P4_ASSERT(rs_keep_aspect_sizing(e, 1, 4u, 3u, 0, 0, 0));
    P4_ASSERT(e[0] == 200 && e[2] == 1000 && e[1] == 0 && e[3] == 600);
    /* Zero guest or bad edge: untouched. */
    int32_t f[4] = { 1, 2, 3, 4 };
    P4_ASSERT(!rs_keep_aspect_sizing(f, 2, 0u, 900u, 0, 0, 0) && f[2] == 3 && f[3] == 4);
    P4_ASSERT(!rs_keep_aspect_sizing(f, 9, 16u, 9u, 0, 0, 0));
    return 0;
}

static int test_hidpi_sync_and_viewport_dpi(void) {
    uint32_t tw = 0u, th = 0u;
    rs_compute_guest_target_resolution(RS_HIDPI_SYNC_LOGICAL, 1920, 1080, 96u, &tw, &th);
    P4_ASSERT(tw == 1920u && th == 1080u);
    rs_compute_guest_target_resolution(RS_HIDPI_SYNC_LOGICAL, 1920, 1080, 144u, &tw, &th);
    P4_ASSERT(tw == 1280u && th == 720u);
    rs_compute_guest_target_resolution(RS_HIDPI_SYNC_LOGICAL, 3840, 2160, 192u, &tw, &th);
    P4_ASSERT(tw == 1920u && th == 1080u);
    rs_compute_guest_target_resolution(RS_HIDPI_SYNC_LOGICAL, 400, 300, 192u, &tw, &th);
    P4_ASSERT(tw == RS_FORCED_W_MIN && th == RS_FORCED_H_MIN);
    rs_compute_guest_target_resolution(RS_HIDPI_SYNC_LOGICAL, 0, 1080, 192u, &tw, &th);
    P4_ASSERT(tw == 0u && th == 0u);
    rs_compute_guest_target_resolution(RS_HIDPI_SYNC_GUEST_NATIVE, 3840, 2160, 192u, &tw, &th);
    P4_ASSERT(tw == 3840u && th == 2160u);
    rs_compute_guest_target_resolution(RS_HIDPI_SYNC_CLIENT_ONLY, 3840, 2160, 192u, &tw, &th);
    P4_ASSERT(tw == 3840u && th == 2160u);

    /* 1:1 + LOGICAL at 192 DPI (200%), centered fit */
    rs_viewport_layout_t vp = rs_compute_viewport_layout_dpi(
        RS_SCALE_ONE_TO_ONE, RS_HIDPI_SYNC_LOGICAL,
        1920, 1120, 640u, 480u, 40, 0, 0, 192u);
    P4_ASSERT(vp.scroll_max_x == 0 && vp.scroll_max_y == 0);
    P4_ASSERT(vp.integer_scale == 2 && vp.crisp_nearest);
    P4_ASSERT(vp.dst_rect.left == 320 && vp.dst_rect.right == 1600);
    P4_ASSERT(vp.dst_rect.top == 100 && vp.dst_rect.bottom == 1060);
    uint32_t gx = 0u, gy = 0u;
    P4_ASSERT(rs_map_client_to_guest_viewport(960, 580, &vp, 640u, 480u, &gx, &gy));
    P4_ASSERT(gx == 320u && gy == 240u);

    /* 1:1 + LOGICAL at 192 DPI (200%), scrolled */
    vp = rs_compute_viewport_layout_dpi(
        RS_SCALE_ONE_TO_ONE, RS_HIDPI_SYNC_LOGICAL,
        1920, 1120, 1280u, 800u, 40, 100, 50, 192u);
    P4_ASSERT(vp.scroll_max_x == 320 && vp.scroll_max_y == 260);
    P4_ASSERT(vp.src_rect.left == 100 && vp.src_rect.right == 1060);
    P4_ASSERT(vp.src_rect.top == 50 && vp.src_rect.bottom == 590);
    P4_ASSERT(vp.dst_rect.left == 0 && vp.dst_rect.right == 1920);
    P4_ASSERT(vp.dst_rect.top == 40 && vp.dst_rect.bottom == 1120);
    P4_ASSERT(vp.crisp_nearest);
    P4_ASSERT(rs_map_client_to_guest_viewport(960, 580, &vp, 1280u, 800u, &gx, &gy));
    P4_ASSERT(gx == 580u && gy == 320u);

    /* 1:1 + LOGICAL at 144 DPI (150%): 800x600 -> 1200x900, non-integer -> smooth */
    vp = rs_compute_viewport_layout_dpi(
        RS_SCALE_ONE_TO_ONE, RS_HIDPI_SYNC_LOGICAL,
        1600, 1240, 800u, 600u, 40, 0, 0, 144u);
    P4_ASSERT(vp.dst_rect.left == 200 && vp.dst_rect.right == 1400);
    P4_ASSERT(vp.dst_rect.top == 190 && vp.dst_rect.bottom == 1090);
    P4_ASSERT(!vp.crisp_nearest);

    /* GUEST_NATIVE & CLIENT_ONLY stay 1:1 physical pixels even at 192 DPI */
    vp = rs_compute_viewport_layout_dpi(
        RS_SCALE_ONE_TO_ONE, RS_HIDPI_SYNC_GUEST_NATIVE,
        1600, 1240, 800u, 600u, 40, 0, 0, 192u);
    P4_ASSERT((vp.dst_rect.right - vp.dst_rect.left) == 800);
    P4_ASSERT((vp.dst_rect.bottom - vp.dst_rect.top) == 600);
    P4_ASSERT(!vp.crisp_nearest);

    vp = rs_compute_viewport_layout_dpi(
        RS_SCALE_ONE_TO_ONE, RS_HIDPI_SYNC_CLIENT_ONLY,
        1600, 1240, 800u, 600u, 40, 0, 0, 192u);
    P4_ASSERT((vp.dst_rect.right - vp.dst_rect.left) == 800);
    P4_ASSERT((vp.dst_rect.bottom - vp.dst_rect.top) == 600);
    P4_ASSERT(!vp.crisp_nearest);

    return 0;
}

typedef struct {
    proven_allocator_t alloc;
    uint8_t          **chunks;
    size_t            *lens;
    size_t             count;
    size_t             cap;
} chunk_capture_t;

static proven_err_t capture_chunk_cb(void *vctx, proven_mem_view_t chunk_frame) {
    chunk_capture_t *c = (chunk_capture_t *)vctx;
    if (c->count >= c->cap) return PROVEN_ERR_OUT_OF_BOUNDS;
    proven_result_mem_mut_t m = c->alloc.alloc_fn(c->alloc.ctx, chunk_frame.size, 8u);
    if (!proven_is_ok(m.err)) return m.err;
    memcpy(m.value.ptr, chunk_frame.ptr, chunk_frame.size);
    c->chunks[c->count] = m.value.ptr;
    c->lens[c->count] = chunk_frame.size;
    ++c->count;
    return PROVEN_OK;
}

typedef struct {
    uint32_t msg_count;
    uint32_t last_type;
    uint64_t last_opaque;
    uint8_t *last_payload;
    size_t   last_len;
    proven_allocator_t alloc;
} rx_capture_t;

static proven_err_t capture_msg_cb(
    void *vctx,
    uint32_t type,
    uint64_t opaque,
    proven_mem_view_t payload) {
    rx_capture_t *r = (rx_capture_t *)vctx;
    ++r->msg_count;
    r->last_type = type;
    r->last_opaque = opaque;
    if (r->last_payload != nullptr) {
        r->alloc.free_fn(r->alloc.ctx, r->last_payload);
        r->last_payload = nullptr;
    }
    r->last_len = payload.size;
    if (payload.size > 0u) {
        proven_result_mem_mut_t m = r->alloc.alloc_fn(r->alloc.ctx, payload.size, 1u);
        if (!proven_is_ok(m.err)) return m.err;
        memcpy(m.value.ptr, payload.ptr, payload.size);
        r->last_payload = m.value.ptr;
    }
    return PROVEN_OK;
}

static int test_vdagent_wire_and_chunking(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* 1. MONITORS_CONFIG height-before-width wire order */
    uint8_t mon[28];
    P4_ASSERT(rs_vdagent_encode_monitors_config(2560u, 1600u, 32u, 10, 20, mon) == PROVEN_OK);
    P4_ASSERT(rs_get_u32_le(mon + 0) == 1u);
    P4_ASSERT(rs_get_u32_le(mon + 8) == 1600u);  /* height first! */
    P4_ASSERT(rs_get_u32_le(mon + 12) == 2560u); /* width second! */
    uint32_t num = 0u, fl = 0u, w = 0u, h = 0u, d = 0u;
    int32_t x = 0, y = 0;
    P4_ASSERT(rs_vdagent_parse_monitors_config(
        (proven_mem_view_t){ .ptr = mon, .size = sizeof(mon) },
        &num, &fl, &w, &h, &d, &x, &y) == PROVEN_OK);
    P4_ASSERT(num == 1u && w == 2560u && h == 1600u && d == 32u && x == 10 && y == 20);

    /* 2. Clipboard selection vs legacy encoding */
    uint8_t g_sel[16], g_nosel[16];
    size_t glen = 0u;
    uint32_t tlist[1] = { RS_VD_AGENT_CLIPBOARD_UTF8_TEXT };
    P4_ASSERT(rs_vdagent_encode_clipboard_grab(true, 0u, tlist, 1u, g_sel, sizeof(g_sel), &glen) == PROVEN_OK);
    P4_ASSERT(glen == 8u);
    uint8_t out_sel = 99u;
    uint32_t out_types[4];
    size_t out_nt = 0u;
    P4_ASSERT(rs_vdagent_parse_clipboard_grab(
        true, (proven_mem_view_t){ .ptr = g_sel, .size = glen }, &out_sel, out_types, 4u, &out_nt) == PROVEN_OK);
    P4_ASSERT(out_sel == 0u && out_nt == 1u && out_types[0] == RS_VD_AGENT_CLIPBOARD_UTF8_TEXT);

    P4_ASSERT(rs_vdagent_encode_clipboard_grab(false, 2u, tlist, 1u, g_nosel, sizeof(g_nosel), &glen) == PROVEN_OK);
    P4_ASSERT(glen == 4u);
    P4_ASSERT(rs_vdagent_parse_clipboard_grab(
        false, (proven_mem_view_t){ .ptr = g_nosel, .size = glen }, &out_sel, out_types, 4u, &out_nt) == PROVEN_OK);
    P4_ASSERT(out_sel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD && out_nt == 1u);

    /* 3. Multi-chunk split (> 2040 bytes) & streaming reassembly */
    uint8_t big[5000];
    for (size_t i = 0u; i < sizeof(big); ++i) big[i] = (uint8_t)((i * 37u + 11u) & 0xffu);
    proven_mem_t cdata = { 0 };
    P4_ASSERT(rs_vdagent_encode_clipboard_data(
        true, 0u, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT,
        (proven_mem_view_t){ .ptr = big, .size = sizeof(big) }, alloc, &cdata) == PROVEN_OK);

    uint8_t *chunks[16] = { 0 };
    size_t clens[16] = { 0 };
    chunk_capture_t cc = { .alloc = alloc, .chunks = chunks, .lens = clens, .cap = 16u };
    P4_ASSERT(rs_vdagent_chunk_message(
        RS_VD_AGENT_CLIPBOARD, 42ULL, proven_mem_view_from_owned(cdata), capture_chunk_cb, &cc) == PROVEN_OK);
    P4_ASSERT(cc.count == 3u);
    P4_ASSERT(clens[0] == RS_VD_AGENT_MAX_DATA_SIZE);
    P4_ASSERT(rs_get_u32_le(chunks[0] + 0) == RS_VD_AGENT_PROTOCOL);
    P4_ASSERT(rs_get_u32_le(chunks[0] + 4) == RS_VD_AGENT_CLIPBOARD);
    for (size_t i = 0u; i < cc.count; ++i) {
        P4_ASSERT(clens[i] <= RS_VD_AGENT_MAX_DATA_SIZE);
    }

    rs_vdagent_rx_t rx;
    rs_vdagent_rx_init(&rx, alloc, RS_VD_AGENT_MAX_MSG_BYTES);
    rx_capture_t rc = { .alloc = alloc };
    for (size_t i = 0u; i < cc.count; ++i) {
        P4_ASSERT(rs_vdagent_rx_feed(
            &rx, (proven_mem_view_t){ .ptr = chunks[i], .size = clens[i] },
            capture_msg_cb, &rc) == PROVEN_OK);
    }
    P4_ASSERT(rc.msg_count == 1u);
    P4_ASSERT(rc.last_type == RS_VD_AGENT_CLIPBOARD);
    P4_ASSERT(rc.last_opaque == 42ULL);
    P4_ASSERT(rc.last_len == cdata.size);
    P4_ASSERT(memcmp(rc.last_payload, cdata.ptr, cdata.size) == 0);

    /* Malformed VDAgentMessage protocol latches corrupt until explicit reset */
    uint8_t bad_msg[RS_VD_AGENT_MSG_HDR_SIZE] = { 0 };
    rs_put_u32_le(bad_msg + 0, 999u);
    rs_put_u32_le(bad_msg + 4, RS_VD_AGENT_ANNOUNCE_CAPABILITIES);
    rs_put_u32_le(bad_msg + 16, 8u);
    P4_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = bad_msg, .size = sizeof(bad_msg) },
        capture_msg_cb, &rc) == PROVEN_ERR_INVALID_FORMAT);
    P4_ASSERT(rx.stream.corrupt);
    rs_vdagent_rx_reset(&rx);

    uint8_t caps_wire[28] = { 0 };
    rs_put_u32_le(caps_wire + 0, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(caps_wire + 4, RS_VD_AGENT_ANNOUNCE_CAPABILITIES);
    rs_put_u64_le(caps_wire + 8, 0u);
    rs_put_u32_le(caps_wire + 16, 8u);
    rs_put_u32_le(caps_wire + 20, 1u);
    rs_put_u32_le(caps_wire + 24, (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION));
    P4_ASSERT(rs_vdagent_rx_feed(
        &rx, (proven_mem_view_t){ .ptr = caps_wire, .size = sizeof(caps_wire) },
        capture_msg_cb, &rc) == PROVEN_OK);
    P4_ASSERT(rc.msg_count == 2u && rc.last_type == RS_VD_AGENT_ANNOUNCE_CAPABILITIES && rc.last_len == 8u);
    bool creq = false;
    uint32_t ccaps = 0u;
    P4_ASSERT(rs_vdagent_parse_announce_caps(
        (proven_mem_view_t){ .ptr = rc.last_payload, .size = rc.last_len },
        &creq, &ccaps) == PROVEN_OK);
    P4_ASSERT(creq && (ccaps & (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION)) != 0u);

    for (size_t i = 0u; i < cc.count; ++i) alloc.free_fn(alloc.ctx, chunks[i]);
    alloc.free_fn(alloc.ctx, cdata.ptr);
    if (rc.last_payload != nullptr) alloc.free_fn(alloc.ctx, rc.last_payload);
    rs_vdagent_rx_destroy(&rx);

    /* 4. Filename sanitization & traversal defense */
    char safe[64];
    P4_ASSERT(rs_vdagent_sanitize_filename(PROVEN_LIT("../../sub/bad:file?.txt"), safe, sizeof(safe)) == PROVEN_OK);
    P4_ASSERT(strcmp(safe, "bad_file_.txt") == 0);
    P4_ASSERT(rs_vdagent_sanitize_filename(PROVEN_LIT("..\\"), safe, sizeof(safe)) == PROVEN_ERR_INVALID_ARG);
    P4_ASSERT(rs_vdagent_sanitize_filename(PROVEN_LIT(".."), safe, sizeof(safe)) == PROVEN_ERR_INVALID_ARG);

    uint8_t xstart[256];
    size_t xslen = 0u;
    P4_ASSERT(rs_vdagent_encode_file_xfer_start(7u, "report.pdf", 123456ULL, xstart, sizeof(xstart), &xslen) == PROVEN_OK);
    uint32_t xid = 0u;
    uint64_t xsz = 0u;
    char xname[64];
    P4_ASSERT(rs_vdagent_parse_file_xfer_start(
        (proven_mem_view_t){ .ptr = xstart, .size = xslen }, &xid, xname, sizeof(xname), &xsz) == PROVEN_OK);
    P4_ASSERT(xid == 7u && strcmp(xname, "report.pdf") == 0 && xsz == 123456ULL);

    /* 5. Line ending normalization */
    proven_u8str_t le = { 0 };
    P4_ASSERT(rs_vdagent_normalize_line_endings(alloc, PROVEN_LIT("a\r\nb\nc\rd"), false, &le) == PROVEN_OK);
    P4_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&le), PROVEN_LIT("a\nb\nc\nd")) == 1);
    proven_u8str_destroy(alloc, &le);
    P4_ASSERT(rs_vdagent_normalize_line_endings(alloc, PROVEN_LIT("a\nb\r\nc"), true, &le) == PROVEN_OK);
    P4_ASSERT(proven_u8str_view_eq(proven_u8str_as_view(&le), PROVEN_LIT("a\r\nb\r\nc")) == 1);
    proven_u8str_destroy(alloc, &le);

    return 0;
}

static int test_bw_meter_and_format(void) {
    rs_bw_meter_t m;
    rs_bw_meter_init(&m);
    uint64_t rx_bps = 0u, tx_bps = 0u;
    rs_bw_meter_sample(&m, 1000u, 0u, 0u, &rx_bps, &tx_bps);
    P4_ASSERT(rx_bps == 0u && tx_bps == 0u);
    rs_bw_meter_sample(&m, 2000u, 2048u * 1024u, 512u * 1024u, &rx_bps, &tx_bps);
    P4_ASSERT(rx_bps == 2048u * 1024u);
    P4_ASSERT(tx_bps == 512u * 1024u);

    char buf[32];
    rs_format_bytes(1536u, buf, sizeof(buf));
    P4_ASSERT(strcmp(buf, "1.5 KiB") == 0);
    rs_format_rate(2097152u, buf, sizeof(buf));
    P4_ASSERT(strcmp(buf, "2.00 MiB/s") == 0);

    /* L-16: Saturating rate computation avoids unsigned wrap when dt_ms < 1000 */
    rs_bw_meter_t msat;
    rs_bw_meter_init(&msat);
    rs_bw_meter_sample(&msat, 1000u, 0u, 0u, &rx_bps, &tx_bps);
    rs_bw_meter_sample(&msat, 1500u, UINT64_MAX - 10u, 500u, &rx_bps, &tx_bps);
    P4_ASSERT(rx_bps == UINT64_MAX && tx_bps == 1000u);
    return 0;
}

/* Mock transport for P5 100x connect/disconnect soak */
typedef struct {
    const uint8_t *rx_buf;
    size_t         rx_len;
    size_t         rx_pos;
    uint8_t       *tx_buf;
    size_t         tx_len;
    size_t         tx_cap;
} p4_mem_transport_t;

static proven_result_size_t p4_mem_read(
    void *ctx,
    proven_mem_mut_t dest,
    proven_net_deadline_t until) {
    (void)until;
    p4_mem_transport_t *m = (p4_mem_transport_t *)ctx;
    if (m->rx_pos >= m->rx_len) return (proven_result_size_t){ .err = PROVEN_OK, .value = 0u };
    size_t avail = m->rx_len - m->rx_pos;
    /* Split reads (7 bytes max) to exercise header/body reassembly every cycle */
    size_t n = dest.size < avail ? dest.size : avail;
    if (n > 7u) n = 7u;
    memcpy(dest.ptr, m->rx_buf + m->rx_pos, n);
    m->rx_pos += n;
    return (proven_result_size_t){ .err = PROVEN_OK, .value = n };
}

static proven_result_size_t p4_mem_write(
    void *ctx,
    proven_mem_view_t src,
    proven_net_deadline_t until) {
    (void)until;
    p4_mem_transport_t *m = (p4_mem_transport_t *)ctx;
    size_t space = (m->tx_cap > m->tx_len) ? (m->tx_cap - m->tx_len) : 0u;
    size_t n = src.size < space ? src.size : space;
    if (n > 0u) {
        memcpy(m->tx_buf + m->tx_len, src.ptr, n);
        m->tx_len += n;
    }
    return (proven_result_size_t){ .err = PROVEN_OK, .value = src.size };
}

static size_t append_mini_msg(uint8_t *dst, size_t off, uint16_t type, const uint8_t *body, uint32_t sz) {
    rs_put_u16_le(dst + off + 0u, type);
    rs_put_u32_le(dst + off + 2u, sz);
    if (sz > 0u && body != nullptr) memcpy(dst + off + 6u, body, sz);
    return off + 6u + sz;
}

static int test_p5_100x_connect_disconnect_soak(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* Build server script: SpiceLinkReply + auth OK + MAIN_INIT + AGENT_CONNECTED_TOKENS + AGENT_DATA(CAPS) */
    uint8_t stream[1024];
    size_t off = 0u;

    /* SpiceLinkReply (mini header + spice auth caps) */
    rs_put_u32_le(stream + 0, RS_SPICE_MAGIC);
    rs_put_u32_le(stream + 4, RS_SPICE_VERSION_MAJOR);
    rs_put_u32_le(stream + 8, RS_SPICE_VERSION_MINOR);
    rs_put_u32_le(stream + 12, 186u);
    uint8_t *rb = stream + 16;
    rs_put_u32_le(rb + 0, RS_SPICE_LINK_ERR_OK);
    memcpy(rb + 4, k_p4_spki_der, sizeof(k_p4_spki_der));
    rs_put_u32_le(rb + 166, 1u);
    rs_put_u32_le(rb + 170, 1u);
    rs_put_u32_le(rb + 174, 178u);
    rs_put_u32_le(rb + 178, (1u << RS_SPICE_COMMON_CAP_AUTH_SPICE) | (1u << RS_SPICE_COMMON_CAP_MINI_HEADER));
    rs_put_u32_le(rb + 182, (1u << RS_SPICE_MAIN_CAP_AGENT_CONNECTED_TOKENS));
    off = 202u;

    /* Auth result: 4 bytes OK */
    rs_put_u32_le(stream + off, RS_SPICE_LINK_ERR_OK);
    off += 4u;

    /* MAIN_INIT */
    uint8_t minit[32] = { 0 };
    rs_put_u32_le(minit + 0, 0x12345678u); /* session_id */
    rs_put_u32_le(minit + 8, 2u);          /* supported_mouse_modes */
    rs_put_u32_le(minit + 12, 2u);         /* current_mouse_mode */
    rs_put_u32_le(minit + 16, 1u);         /* agent_connected */
    rs_put_u32_le(minit + 20, 16u);        /* agent_tokens */
    off = append_mini_msg(stream, off, RS_SPICE_MSG_MAIN_INIT, minit, sizeof(minit));

    /* MAIN_AGENT_DATA containing raw VDAgentMessage ANNOUNCE_CAPABILITIES */
    uint8_t caps_msg[28];
    rs_put_u32_le(caps_msg + 0, RS_VD_AGENT_PROTOCOL);
    rs_put_u32_le(caps_msg + 4, RS_VD_AGENT_ANNOUNCE_CAPABILITIES);
    rs_put_u64_le(caps_msg + 8, 0u);
    rs_put_u32_le(caps_msg + 16, 8u);
    rs_put_u32_le(caps_msg + 20, 1u); /* request=1 */
    rs_put_u32_le(caps_msg + 24, (1u << RS_VD_AGENT_CAP_CLIPBOARD_SELECTION) | (1u << RS_VD_AGENT_CAP_GUEST_LINEEND_LF));
    off = append_mini_msg(stream, off, RS_SPICE_MSG_MAIN_AGENT_DATA, caps_msg, sizeof(caps_msg));

    uint8_t tx_buf[1024];
    for (int iter = 0; iter < 100; ++iter) {
        p4_mem_transport_t mt = {
            .rx_buf = stream,
            .rx_len = off,
            .tx_buf = tx_buf,
            .tx_cap = sizeof(tx_buf),
        };
        proven_transport_t tr = {
            .ctx = &mt,
            .read_fn = p4_mem_read,
            .write_fn = p4_mem_write,
        };

        rs_spice_channel_t ch = { 0 };
        rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
        rs_spice_handshake_opts_t ho = {
            .password = PROVEN_LIT("test-secret"),
            .connection_id = 0u,
            .channel_type = RS_SPICE_CH_MAIN,
            .channel_id = 0u,
            .channel_caps = (1u << RS_SPICE_MAIN_CAP_AGENT_CONNECTED_TOKENS),
        };
        P4_ASSERT(rs_spice_channel_handshake_transport(
            tr, &ho, proven_net_deadline_in(2000u), &ch, &lerr) == PROVEN_OK);
        P4_ASSERT(lerr == RS_SPICE_LINK_ERR_OK);

        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        P4_ASSERT(rs_spice_channel_read_msg(&ch, alloc, proven_net_deadline_in(2000u), &hdr, &body) == PROVEN_OK);
        P4_ASSERT(hdr.type == RS_SPICE_MSG_MAIN_INIT);
        rs_spice_main_init_t mi = { 0 };
        P4_ASSERT(rs_spice_parse_main_init(proven_mem_view_from_owned(body), &mi) == PROVEN_OK);
        alloc.free_fn(alloc.ctx, body.ptr);
        P4_ASSERT(mi.session_id == 0x12345678u && mi.agent_connected == 1u);

        rs_vdagent_rx_t rx;
        rs_vdagent_rx_init(&rx, alloc, RS_VD_AGENT_MAX_MSG_BYTES);
        rx_capture_t rc = { .alloc = alloc };
        P4_ASSERT(rs_spice_channel_read_msg(&ch, alloc, proven_net_deadline_in(2000u), &hdr, &body) == PROVEN_OK);
        P4_ASSERT(hdr.type == RS_SPICE_MSG_MAIN_AGENT_DATA);
        P4_ASSERT(rs_vdagent_rx_feed(&rx, proven_mem_view_from_owned(body), capture_msg_cb, &rc) == PROVEN_OK);
        alloc.free_fn(alloc.ctx, body.ptr);
        P4_ASSERT(rc.msg_count == 1u && rc.last_type == RS_VD_AGENT_ANNOUNCE_CAPABILITIES);

        uint8_t mon[28];
        P4_ASSERT(rs_vdagent_encode_monitors_config(1920u, 1080u, 32u, 0, 0, mon) == PROVEN_OK);
        P4_ASSERT(rs_spice_channel_write_msg(
            &ch, RS_SPICE_MSGC_MAIN_AGENT_DATA,
            (proven_mem_view_t){ .ptr = mon, .size = sizeof(mon) },
            proven_net_deadline_in(2000u)) == PROVEN_OK);

        uint64_t rxb = 0u, txb = 0u, rxm = 0u, txm = 0u;
        rs_spice_channel_get_stats(&ch, &rxb, &txb, &rxm, &txm);
        P4_ASSERT(rxm == 2u && txm == 1u && rxb > 0u && txb > 0u);

        rs_display_state_t disp;
        rs_display_init(&disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
        uint8_t sc[20];
        rs_put_u32_le(sc + 0, 0u);
        rs_put_u32_le(sc + 4, 64u);
        rs_put_u32_le(sc + 8, 64u);
        rs_put_u32_le(sc + 12, RS_SPICE_SURFACE_FMT_32_xRGB);
        rs_put_u32_le(sc + 16, RS_SPICE_SURFACE_FLAG_PRIMARY);
        P4_ASSERT(rs_display_handle_msg(
            &disp, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
            (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) }) == PROVEN_OK);
        rs_display_destroy(&disp);

        if (rc.last_payload != nullptr) alloc.free_fn(alloc.ctx, rc.last_payload);
        rs_vdagent_rx_destroy(&rx);
        rs_spice_channel_close(&ch);
    }
    return 0;
}

typedef struct {
    size_t frames;
} p4_noop_cap_t;

static proven_err_t p4_webdav_demux_cb(void *ctx, int64_t cid, proven_mem_view_t payload) {
    (void)cid;
    (void)payload;
    ++((p4_noop_cap_t *)ctx)->frames;
    return PROVEN_OK;
}

static proven_err_t p4_webdav_tx_cb(void *ctx, proven_mem_view_t mux_frame) {
    (void)mux_frame;
    ++((p4_noop_cap_t *)ctx)->frames;
    return PROVEN_OK;
}

static proven_err_t p4_usb_pkt_cb(
    void *ctx,
    uint32_t pkt_type,
    uint64_t pkt_id,
    proven_mem_view_t body) {
    (void)pkt_type;
    (void)pkt_id;
    (void)body;
    ++((p4_noop_cap_t *)ctx)->frames;
    return PROVEN_OK;
}

static int test_p5_multichannel_lifecycle_soak(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    uint8_t wd_mux[128];
    size_t wd_mux_len = 0u;
    static const char k_wd_req[] = "OPTIONS / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\n\r\n";
    P4_ASSERT(proven_is_ok(rs_webdav_mux_encode_frame(
        1, (proven_mem_view_t){ .ptr = (const uint8_t *)k_wd_req, .size = sizeof(k_wd_req) - 1u },
        wd_mux, sizeof(wd_mux), &wd_mux_len)));

    uint8_t usb_wire[64];
    size_t usb_len = 0u;
    uint8_t usb_bh[10];
    size_t usb_bh_len = 0u;
    rs_usb_bulk_hdr_t bh = { .endpoint = 0x81u, .status = RS_USB_REDIR_SUCCESS, .length = 4u, .stream_id = 0u };
    P4_ASSERT(proven_is_ok(rs_usb_encode_bulk_hdr(&bh, true, usb_bh, sizeof(usb_bh), &usb_bh_len)));
    static const uint8_t k_usb_data[4] = { 1u, 2u, 3u, 4u };
    P4_ASSERT(proven_is_ok(rs_usb_encode_packet(
        true, RS_USB_REDIR_BULK_PACKET, 42u,
        (proven_mem_view_t){ .ptr = usb_bh, .size = usb_bh_len },
        (proven_mem_view_t){ .ptr = k_usb_data, .size = sizeof(k_usb_data) },
        usb_wire, sizeof(usb_wire), &usb_len)));

    for (int iter = 0; iter < 250; ++iter) {
        /* 1. Audio Playback + Record lifecycle */
        rs_audio_playback_state_t pb;
        rs_audio_record_state_t rec;
        rs_audio_playback_init(&pb);
        rs_audio_record_init(&rec);
        uint8_t mode_msg[6];
        rs_put_u32_le(mode_msg, 10u);
        rs_put_u16_le(mode_msg + 4u, RS_SPICE_AUDIO_DATA_MODE_RAW);
        P4_ASSERT(proven_is_ok(rs_audio_playback_handle_msg(
            &pb, RS_SPICE_MSG_PLAYBACK_MODE,
            (proven_mem_view_t){ .ptr = mode_msg, .size = 6u }, nullptr, nullptr)));
        uint8_t start_msg[10];
        rs_put_u32_le(start_msg + 0u, 2u);
        rs_put_u16_le(start_msg + 4u, RS_SPICE_AUDIO_FMT_S16);
        rs_put_u32_le(start_msg + 6u, 48000u);
        P4_ASSERT(proven_is_ok(rs_audio_playback_handle_msg(
            &pb, RS_SPICE_MSG_PLAYBACK_START,
            (proven_mem_view_t){ .ptr = start_msg, .size = 10u }, nullptr, nullptr)));
        uint8_t pcm_msg[20] = { 0 };
        P4_ASSERT(proven_is_ok(rs_audio_playback_handle_msg(
            &pb, RS_SPICE_MSG_PLAYBACK_DATA,
            (proven_mem_view_t){ .ptr = pcm_msg, .size = sizeof(pcm_msg) }, nullptr, nullptr)));
        P4_ASSERT(proven_is_ok(rs_audio_playback_handle_msg(
            &pb, RS_SPICE_MSG_PLAYBACK_STOP, (proven_mem_view_t){ 0 }, nullptr, nullptr)));
        P4_ASSERT(proven_is_ok(rs_audio_record_handle_msg(
            &rec, RS_SPICE_MSG_RECORD_START,
            (proven_mem_view_t){ .ptr = start_msg, .size = 10u }, nullptr, nullptr)));
        P4_ASSERT(proven_is_ok(rs_audio_record_handle_msg(
            &rec, RS_SPICE_MSG_RECORD_STOP, (proven_mem_view_t){ 0 }, nullptr, nullptr)));

        /* 2. Display multi-head + primary surface + FILL */
        rs_display_state_t disp;
        rs_display_init(&disp, alloc, RS_DISPLAY_DEFAULT_QUOTA);
        uint8_t sc[20];
        rs_put_u32_le(sc + 0u, 0u);
        rs_put_u32_le(sc + 4u, 128u);
        rs_put_u32_le(sc + 8u, 64u);
        rs_put_u32_le(sc + 12u, RS_SPICE_SURFACE_FMT_32_xRGB);
        rs_put_u32_le(sc + 16u, RS_SPICE_SURFACE_FLAG_PRIMARY);
        P4_ASSERT(proven_is_ok(rs_display_handle_msg(
            &disp, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
            (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) })));
        uint8_t mc[4u + 2u * 28u] = { 0 };
        rs_put_u16_le(mc + 0u, 2u);
        rs_put_u16_le(mc + 2u, 4u);
        rs_put_u32_le(mc + 4u + 8u, 64u);
        rs_put_u32_le(mc + 4u + 12u, 64u);
        rs_put_u32_le(mc + 32u + 0u, 1u);
        rs_put_u32_le(mc + 32u + 8u, 64u);
        rs_put_u32_le(mc + 32u + 12u, 64u);
        rs_put_u32_le(mc + 32u + 16u, 64u);
        P4_ASSERT(proven_is_ok(rs_display_handle_msg(
            &disp, RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG,
            (proven_mem_view_t){ .ptr = mc, .size = sizeof(mc) })));
        rs_display_destroy(&disp);

        /* 3. WebDAV demux + server + path jail */
        p4_noop_cap_t wd_cap = { 0 };
        rs_webdav_demux_t demux;
        rs_webdav_demux_init(&demux, alloc);
        P4_ASSERT(proven_is_ok(rs_webdav_demux_feed(
            &demux, (proven_mem_view_t){ .ptr = wd_mux, .size = wd_mux_len },
            p4_webdav_demux_cb, &wd_cap)));
        rs_webdav_demux_destroy(&demux);
        P4_ASSERT(wd_cap.frames == 1u);

        rs_webdav_fs_t fs = { 0 };
        rs_webdav_server_t srv;
        p4_noop_cap_t srv_cap = { 0 };
        rs_webdav_server_init(&srv, alloc, &fs, true, p4_webdav_tx_cb, &srv_cap);
        P4_ASSERT(proven_is_ok(rs_webdav_server_on_frame(
            &srv, 1, (proven_mem_view_t){ .ptr = (const uint8_t *)k_wd_req, .size = sizeof(k_wd_req) - 1u })));
        rs_webdav_server_destroy(&srv);
        P4_ASSERT(srv_cap.frames >= 1u);
        char rel[64];
        P4_ASSERT(!proven_is_ok(rs_webdav_normalize_path("/../etc/passwd", rel, sizeof(rel))));

        /* 4. Smartcard VSC encode/parse/state */
        rs_scard_state_t scard;
        rs_scard_state_init(&scard);
        size_t sc_slot = 0u;
        P4_ASSERT(proven_is_ok(rs_scard_register_pending(&scard, "SoakReader", &sc_slot)));
        P4_ASSERT(proven_is_ok(rs_scard_on_vsc_error(&scard, 7u, 0u, &sc_slot)));
        uint8_t vsc[64];
        size_t vlen = 0u;
        static const uint8_t k_apdu[] = { 0x00u, 0xA4u, 0x04u, 0x00u };
        P4_ASSERT(proven_is_ok(rs_vsc_encode_apdu(
            7u, (proven_mem_view_t){ .ptr = k_apdu, .size = sizeof(k_apdu) },
            vsc, sizeof(vsc), &vlen)));
        uint32_t vtype = 0u, vrid = 0u;
        proven_mem_view_t vpl = { 0 };
        P4_ASSERT(proven_is_ok(rs_vsc_parse(
            (proven_mem_view_t){ .ptr = vsc, .size = vlen }, &vtype, &vrid, &vpl)));
        P4_ASSERT(vtype == RS_VSC_APDU && vrid == 7u && vpl.size == sizeof(k_apdu));

        /* 5. USBRedir 64-bit streaming parser */
        rs_usb_parser_t up;
        rs_usb_parser_init(&up, alloc, true);
        p4_noop_cap_t usb_cap = { 0 };
        P4_ASSERT(proven_is_ok(rs_usb_parser_feed(
            &up, (proven_mem_view_t){ .ptr = usb_wire, .size = usb_len },
            p4_usb_pkt_cb, &usb_cap)));
        rs_usb_parser_reset(&up);
        rs_usb_parser_destroy(&up);
        P4_ASSERT(usb_cap.frames == 1u);

        /* 6. Cursor + Inputs + VDAgent */
        rs_cursor_state_t cur;
        rs_cursor_init(&cur, alloc);
        rs_inputs_state_t inp;
        rs_inputs_state_init(&inp);
        rs_vdagent_rx_t vrx;
        rs_vdagent_rx_init(&vrx, alloc, RS_VD_AGENT_MAX_MSG_BYTES);
        rs_vdagent_rx_destroy(&vrx);
        rs_cursor_destroy(&cur);
    }
    return 0;
}

static int test_d3d11_uv_rect(void) {
    rs_uv_rect_t uv = { 0 };
    /* Full surface when empty rect passed */
    P4_ASSERT(rs_compute_uv_rect(1920u, 1080u, (rs_rect_i32_t){ 0, 0, 0, 0 }, &uv));
    P4_ASSERT(uv.u0 == 0.0f && uv.v0 == 0.0f && uv.u_span == 1.0f && uv.v_span == 1.0f);

    /* Right-half sub-monitor head with out-of-bounds clamp */
    P4_ASSERT(rs_compute_uv_rect(2000u, 1000u, (rs_rect_i32_t){ 1000, -50, 2500, 500 }, &uv));
    P4_ASSERT(uv.u0 > 0.499f && uv.u0 < 0.501f);
    P4_ASSERT(uv.v0 == 0.0f);
    P4_ASSERT(uv.u_span > 0.499f && uv.u_span < 0.501f);
    P4_ASSERT(uv.v_span > 0.499f && uv.v_span < 0.501f);

    /* Reject invalid zero surface or completely outside rect */
    P4_ASSERT(!rs_compute_uv_rect(0u, 1080u, (rs_rect_i32_t){ 0, 0, 10, 10 }, &uv));
    P4_ASSERT(!rs_compute_uv_rect(100u, 100u, (rs_rect_i32_t){ 200, 0, 300, 100 }, &uv));
    P4_ASSERT(!rs_compute_uv_rect(100u, 100u, (rs_rect_i32_t){ 0, 0, 10, 10 }, nullptr));
    return 0;
}

static int test_batch3_vdagent_helpers(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    /* M-19: 0-word (4B) and 2-word (12B) ANNOUNCE_CAPABILITIES */
    uint8_t ac0[4];
    rs_put_u32_le(ac0, 1u);
    bool req = false;
    uint32_t c0 = 0xdeadbeefu;
    P4_ASSERT(rs_vdagent_parse_announce_caps(
        (proven_mem_view_t){ .ptr = ac0, .size = sizeof(ac0) }, &req, &c0) == PROVEN_OK);
    P4_ASSERT(req && c0 == 0u);

    uint8_t ac2[12];
    rs_put_u32_le(ac2 + 0, 0u);
    rs_put_u32_le(ac2 + 4, 0x11223344u);
    rs_put_u32_le(ac2 + 8, 0x55667788u);
    uint32_t caps2[2] = { 0 };
    size_t nwords = 0u;
    P4_ASSERT(rs_vdagent_parse_announce_caps_ex(
        (proven_mem_view_t){ .ptr = ac2, .size = sizeof(ac2) }, &req, caps2, 2u, &nwords) == PROVEN_OK);
    P4_ASSERT(!req && nwords == 2u && caps2[0] == 0x11223344u && caps2[1] == 0x55667788u);

    /* H-19: MAX_CLIPBOARD round-trip */
    uint8_t mcb[4];
    int32_t mval = 0;
    P4_ASSERT(rs_vdagent_encode_max_clipboard(2 * 1024 * 1024, mcb) == PROVEN_OK);
    P4_ASSERT(rs_vdagent_parse_max_clipboard(
        (proven_mem_view_t){ .ptr = mcb, .size = sizeof(mcb) }, &mval) == PROVEN_OK);
    P4_ASSERT(mval == 2 * 1024 * 1024);

    /* M-21: CLIPBOARD_GRAB >16 types scanning */
    uint8_t grab30[4 + 30 * 4] = { 0 };
    grab30[0] = RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    for (uint32_t i = 0u; i < 30u; ++i) {
        rs_put_u32_le(grab30 + 4u + i * 4u, (i == 25u) ? RS_VD_AGENT_CLIPBOARD_UTF8_TEXT : (100u + i));
    }
    uint8_t gsel = 99u;
    bool found = false;
    P4_ASSERT(rs_vdagent_clipboard_grab_has_type(
        true, (proven_mem_view_t){ .ptr = grab30, .size = sizeof(grab30) },
        &gsel, RS_VD_AGENT_CLIPBOARD_UTF8_TEXT, &found) == PROVEN_OK);
    P4_ASSERT(gsel == RS_VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD && found);

    /* M-23: >16 KiB line-ending normalization round-trip */
    const size_t nlines = 2200u;
    size_t lf_len = nlines * 9u;
    proven_result_mem_mut_t lm = alloc.alloc_fn(alloc.ctx, lf_len, 1u);
    P4_ASSERT(proven_is_ok(lm.err));
    for (size_t i = 0u; i < nlines; ++i) {
        memcpy(lm.value.ptr + i * 9u, "abcdefgh\n", 9u);
    }
    proven_u8str_t crlf = { 0 };
    proven_u8str_t back_lf = { 0 };
    P4_ASSERT(rs_vdagent_normalize_line_endings(
        alloc, (proven_u8str_view_t){ .ptr = lm.value.ptr, .size = lf_len }, true, &crlf) == PROVEN_OK);
    proven_u8str_view_t cv = proven_u8str_as_view(&crlf);
    P4_ASSERT(cv.size == nlines * 10u);
    P4_ASSERT(rs_vdagent_normalize_line_endings(alloc, cv, false, &back_lf) == PROVEN_OK);
    proven_u8str_view_t bv = proven_u8str_as_view(&back_lf);
    P4_ASSERT(bv.size == lf_len && memcmp(bv.ptr, lm.value.ptr, lf_len) == 0);
    proven_u8str_destroy(alloc, &back_lf);
    proven_u8str_destroy(alloc, &crlf);
    alloc.free_fn(alloc.ctx, lm.value.ptr);
    return 0;
}

int test_p4_run_all(void) {
    if (test_settings_and_config_roundtrip() != 0) return 1;
    if (test_scaling_modes_and_mapping() != 0) return 1;
    if (test_fit_window_to_guest() != 0) return 1;
    if (test_keep_aspect_sizing() != 0) return 1;
    if (test_hidpi_sync_and_viewport_dpi() != 0) return 1;
    if (test_vdagent_wire_and_chunking() != 0) return 1;
    if (test_bw_meter_and_format() != 0) return 1;
    if (test_p5_100x_connect_disconnect_soak() != 0) return 1;
    if (test_p5_multichannel_lifecycle_soak() != 0) return 1;
    if (test_d3d11_uv_rect() != 0) return 1;
    if (test_batch3_vdagent_helpers() != 0) return 1;
    printf("rubraspice test_p4: all settings, scaling, vdagent, bandwidth, and 100x/250x soaks passed\n");
    return 0;
}
