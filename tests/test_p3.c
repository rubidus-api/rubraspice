/* SPDX-License-Identifier: MIT */
#include "test_p3.h"

#include "rs_cursor.h"
#include "rs_display.h"
#include "rs_inputs.h"
#include "rs_profiles.h"
#include "rs_spice_conn.h"
#include "rs_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "rs_video.h"
#include "test_video_samples.h"
#include "win_codec.h"
#include "win_d3d11.h"
#endif

#define P3_ASSERT(expr)                                                            \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static int test_inputs_wire_scancodes_and_tracker(void) {
    /* XT break scancode conversion */
    P3_ASSERT(rs_xt_make_to_break(0u) == 0u);
    P3_ASSERT(rs_xt_make_to_break(0x1eu) == 0x9eu);
    P3_ASSERT(rs_xt_make_to_break(0x53e0u) == 0xd3e0u);
    P3_ASSERT(rs_xt_make_to_break(0xf2u) == 0xf2u);
    P3_ASSERT(rs_xt_make_to_break(0xf1u) == 0xf1u);

    /* Windows lParam -> XT Set 1 scancode mapping */
    P3_ASSERT(rs_win_lparam_to_xt_scancode('A', 0x001e0001u) == 0x1eu);
    P3_ASSERT(rs_win_lparam_to_xt_scancode(0x2eu, 0x01530001u) == 0x53e0u); /* VK_DELETE */
    P3_ASSERT(rs_win_lparam_to_xt_scancode(0x90u, 0x01450001u) == 0x45u);   /* VK_NUMLOCK */
    /* Hangul/Hanja: right Alt / right Ctrl scancodes with a break code, whatever key made them
     * (a dedicated key reports 0x72/0x71, right Alt on a Korean layout reports E0 38). */
    P3_ASSERT(rs_win_lparam_to_xt_scancode(0x15u, 0x00000001u) == 0x38e0u); /* Hangul */
    P3_ASSERT(rs_win_lparam_to_xt_scancode(0x15u, 0x01380001u) == 0x38e0u); /* Hangul from right Alt */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x15u, 0x72u, false) == 0x38e0u); /* dedicated Hangul key */
    P3_ASSERT(rs_win_lparam_to_xt_scancode(0x19u, 0x00000001u) == 0x1de0u); /* Hanja */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x19u, 0x71u, false) == 0x1de0u); /* dedicated Hanja key */
    P3_ASSERT(!rs_xt_is_make_only(0x38e0u) && !rs_xt_is_make_only(0x1de0u));
    P3_ASSERT(rs_xt_make_to_break(0x38e0u) == 0xb8e0u);   /* E0 B8: the release is sent */
    P3_ASSERT(rs_xt_make_to_break(0x1de0u) == 0x9de0u);
    {   /* a held Hangul key is let go by release-all like any other key */
        rs_input_tracker_t trk;
        rs_input_tracker_init(&trk);
        rs_input_tracker_on_key(&trk, rs_win_llhook_to_xt_scancode(0x15u, 0x38u, true), true);
        uint32_t held[2] = { 0u, 0u };
        uint32_t bmask = 0u;
        P3_ASSERT(rs_input_tracker_drain(&trk, held, 2u, &bmask) == 1u);
        P3_ASSERT(held[0] == 0x38e0u);
    }
    P3_ASSERT(rs_win_lparam_to_xt_scancode('A', 0u) == 0u);

    /* WH_KEYBOARD_LL scancode mapper (Win/Apps/PrintScreen/RightShift/NumLock/Extended) */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x5bu, 0x5bu, true) == 0x5be0u);  /* VK_LWIN */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x5cu, 0x5cu, true) == 0x5ce0u);  /* VK_RWIN */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x5du, 0x5du, true) == 0x5de0u);  /* VK_APPS */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x09u, 0x0fu, false) == 0x0fu);   /* VK_TAB */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x90u, 0x45u, true) == 0x45u);    /* VK_NUMLOCK */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x2cu, 0x37u, true) == 0x37e0u);  /* VK_SNAPSHOT */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x2eu, 0x53u, true) == 0x53e0u);  /* VK_DELETE */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x15u, 0x00u, false) == 0x38e0u); /* VK_HANGUL */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0x19u, 0x00u, false) == 0x1de0u); /* VK_HANJA */
    P3_ASSERT(rs_win_llhook_to_xt_scancode(0xa1u, 0x36u, false) == 0x36u);   /* VK_RSHIFT */

    /* Wire encoders (SPICE v2 flags16 sizes) */
    uint8_t b4[4];
    rs_inputs_encode_key_down(0x53e0u, b4);
    P3_ASSERT(b4[0] == 0xe0u && b4[1] == 0x53u && b4[2] == 0u && b4[3] == 0u);
    rs_inputs_encode_key_up(0x53e0u, b4);
    P3_ASSERT(b4[0] == 0xe0u && b4[1] == 0xd3u && b4[2] == 0u && b4[3] == 0u);
    uint8_t b2[2];
    rs_inputs_encode_key_modifiers(0x07u, b2);
    P3_ASSERT(rs_get_u16_le(b2) == 7u);

    uint8_t b10[10];
    rs_inputs_encode_mouse_motion(-5, 12, RS_SPICE_MOUSE_BUTTON_MASK_LEFT, b10);
    P3_ASSERT(rs_get_i32_le(b10 + 0) == -5);
    P3_ASSERT(rs_get_i32_le(b10 + 4) == 12);
    P3_ASSERT(rs_get_u16_le(b10 + 8) == RS_SPICE_MOUSE_BUTTON_MASK_LEFT);

    uint8_t b11[11];
    rs_inputs_encode_mouse_position(1024u, 768u, RS_SPICE_MOUSE_BUTTON_MASK_RIGHT, 2u, b11);
    P3_ASSERT(rs_get_u32_le(b11 + 0) == 1024u);
    P3_ASSERT(rs_get_u32_le(b11 + 4) == 768u);
    P3_ASSERT(rs_get_u16_le(b11 + 8) == RS_SPICE_MOUSE_BUTTON_MASK_RIGHT);
    P3_ASSERT(b11[10] == 2u);

    uint8_t b3[3];
    rs_inputs_encode_mouse_button(RS_SPICE_MOUSE_BUTTON_LEFT, RS_SPICE_MOUSE_BUTTON_MASK_LEFT, b3);
    P3_ASSERT(b3[0] == RS_SPICE_MOUSE_BUTTON_LEFT);
    P3_ASSERT(rs_get_u16_le(b3 + 1) == RS_SPICE_MOUSE_BUTTON_MASK_LEFT);

    /* Inputs server message handler (wire flags16 = 2 bytes per spice.proto) */
    rs_inputs_state_t ist;
    rs_inputs_state_init(&ist);
    uint8_t mod_wire[4];
    rs_put_u16_le(mod_wire, RS_SPICE_MOD_NUM_LOCK);
    P3_ASSERT(rs_inputs_handle_msg(
        &ist, RS_SPICE_MSG_INPUTS_INIT,
        (proven_mem_view_t){ .ptr = mod_wire, .size = 2u }) == PROVEN_OK);
    P3_ASSERT(ist.initialized && ist.server_modifiers == RS_SPICE_MOD_NUM_LOCK);

    rs_put_u32_le(mod_wire, RS_SPICE_MOD_CAPS_LOCK | RS_SPICE_MOD_NUM_LOCK);
    P3_ASSERT(rs_inputs_handle_msg(
        &ist, RS_SPICE_MSG_INPUTS_KEY_MODIFIERS,
        (proven_mem_view_t){ .ptr = mod_wire, .size = 4u }) == PROVEN_OK);
    P3_ASSERT(ist.server_modifiers == (RS_SPICE_MOD_CAPS_LOCK | RS_SPICE_MOD_NUM_LOCK));

    ist.motions_in_flight = 7u;
    P3_ASSERT(rs_inputs_handle_msg(
        &ist, RS_SPICE_MSG_INPUTS_MOUSE_MOTION_ACK,
        (proven_mem_view_t){ 0 }) == PROVEN_OK);
    P3_ASSERT(ist.motions_in_flight == 3u);
    P3_ASSERT(rs_inputs_handle_msg(
        &ist, RS_SPICE_MSG_INPUTS_MOUSE_MOTION_ACK,
        (proven_mem_view_t){ 0 }) == PROVEN_OK);
    P3_ASSERT(ist.motions_in_flight == 0u);
    P3_ASSERT(rs_inputs_handle_msg(
        &ist, RS_SPICE_MSG_INPUTS_INIT,
        (proven_mem_view_t){ .ptr = mod_wire, .size = 1u }) == PROVEN_ERR_INVALID_FORMAT);

    /* Input tracker & release drain */
    rs_input_tracker_t trk;
    rs_input_tracker_init(&trk);
    rs_input_tracker_on_key(&trk, 0x1du, true);
    rs_input_tracker_on_key(&trk, 0x1eu, true);
    rs_input_tracker_on_key(&trk, 0x1eu, false);
    rs_input_tracker_on_key(&trk, 0x53e0u, true);
    rs_input_tracker_on_mouse_button(&trk, RS_SPICE_MOUSE_BUTTON_LEFT, true);
    rs_input_tracker_on_mouse_button(&trk, RS_SPICE_MOUSE_BUTTON_RIGHT, true);
    rs_input_tracker_on_mouse_button(&trk, RS_SPICE_MOUSE_BUTTON_RIGHT, false);

    uint32_t drained[8] = { 0 };
    uint32_t bmask = 0u;
    size_t dcount = rs_input_tracker_drain(&trk, drained, 8u, &bmask);
    P3_ASSERT(dcount == 2u);
    P3_ASSERT(bmask == RS_SPICE_MOUSE_BUTTON_MASK_LEFT);
    P3_ASSERT((drained[0] == 0x1du && drained[1] == 0x53e0u) ||
              (drained[0] == 0x53e0u && drained[1] == 0x1du));
    P3_ASSERT(rs_input_tracker_drain(&trk, drained, 8u, &bmask) == 0u);
    P3_ASSERT(bmask == 0u);

    /* Release-all with null channel resets cleanly without error */
    rs_input_tracker_on_key(&trk, 0x38u, true);
    P3_ASSERT(rs_input_tracker_release_all(&trk, nullptr, proven_net_deadline_in(100)) == PROVEN_OK);
    P3_ASSERT(rs_input_tracker_drain(&trk, drained, 8u, &bmask) == 0u);

    /* RFC-0006 L-19: wheel steps */
    int rest = 0;
    P3_ASSERT(rs_wheel_steps(&rest, 120) == 1 && rs_wheel_steps(&rest, -120) == -1 && rest == 0);
    P3_ASSERT(rs_wheel_steps(&rest, 40) == 0 && rs_wheel_steps(&rest, 40) == 0 && rs_wheel_steps(&rest, 40) == 1);
    P3_ASSERT(rs_wheel_steps(&rest, 300) == 2 && rest == 60 && rs_wheel_steps(&rest, -90) == 0 && rest == -90);
    P3_ASSERT(rs_wheel_steps(&rest, -30) == -1 && rest == 0 && rs_wheel_steps(&rest, 32767) == 16);

    /* Fit rect and client->guest mapping with 40px top toolbar inset */
    rs_rect_i32_t fit = rs_compute_fit_rect(1280, 800, 2560u, 1600u, 40);
    P3_ASSERT(fit.left == 32 && fit.top == 40 && fit.right == 1248 && fit.bottom == 800);

    uint32_t gx = 0u, gy = 0u;
    P3_ASSERT(!rs_map_client_to_guest(640, 10, fit, 2560u, 1600u, &gx, &gy));  /* toolbar */
    P3_ASSERT(!rs_map_client_to_guest(10, 400, fit, 2560u, 1600u, &gx, &gy)); /* pillarbox left */
    P3_ASSERT(!rs_map_client_to_guest(1260, 400, fit, 2560u, 1600u, &gx, &gy));
    P3_ASSERT(rs_map_client_to_guest(32, 40, fit, 2560u, 1600u, &gx, &gy));
    P3_ASSERT(gx == 0u && gy == 0u);
    P3_ASSERT(rs_map_client_to_guest(640, 420, fit, 2560u, 1600u, &gx, &gy));
    P3_ASSERT(gx == 1280u && gy == 800u);

    /* M-18: Make-only keys (Hangul 0xf2, Hanja 0xf1) skip key_up TX & tracker */
    P3_ASSERT(rs_xt_is_make_only(0xf2u) && rs_xt_is_make_only(0xf1u) && !rs_xt_is_make_only(0x1eu));
    rs_input_tracker_on_key(&trk, 0xf2u, true);
    rs_input_tracker_on_key(&trk, 0xf1u, true);
    P3_ASSERT(rs_input_tracker_drain(&trk, drained, 8u, &bmask) == 0u);

    proven_net_conn_t ipair[2];
    P3_ASSERT(proven_net_pair(&ipair[0], &ipair[1]) == PROVEN_OK);
    rs_spice_channel_t ich = { .transport = proven_net_conn_transport(&ipair[0]), .mini_header = true };
    proven_transport_t ipeer = proven_net_conn_transport(&ipair[1]);
    P3_ASSERT(rs_inputs_send_key_up(&ich, 0xf2u, proven_net_deadline_in(500u)) == PROVEN_OK);
    uint8_t sink_b[8];
    proven_result_size_t pr = proven_transport_read(
        ipeer, (proven_mem_mut_t){ .ptr = sink_b, .size = sizeof(sink_b) }, PROVEN_NET_DONT_WAIT);
    P3_ASSERT(pr.err == PROVEN_ERR_TIMEOUT);
    (void)proven_net_close(&ipair[0]);
    (void)proven_net_close(&ipair[1]);

    return 0;
}

static size_t build_cursor_blob(
    uint8_t *dst,
    uint16_t flags,
    uint64_t unique,
    uint8_t ctype,
    uint16_t w,
    uint16_t h,
    uint16_t hx,
    uint16_t hy,
    const uint8_t *data,
    size_t data_len) {
    rs_put_u16_le(dst + 0, flags);
    if ((flags & RS_SPICE_CURSOR_FLAG_NONE) != 0u) return 2u;
    rs_put_u64_le(dst + 2, unique);
    dst[10] = ctype;
    rs_put_u16_le(dst + 11, w);
    rs_put_u16_le(dst + 13, h);
    rs_put_u16_le(dst + 15, hx);
    rs_put_u16_le(dst + 17, hy);
    if (data_len > 0u && data != nullptr) {
        memcpy(dst + 19u, data, data_len);
    }
    return 19u + data_len;
}

static int test_cursor_decode_cache_and_bounds(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_cursor_state_t st;
    rs_cursor_init(&st, alloc);

    /* CURSOR_INIT with 2x2 ALPHA + CACHE_ME */
    uint8_t msg[1280];
    memset(msg, 0, sizeof(msg));
    rs_put_u16_le(msg + 0, 100u);
    rs_put_u16_le(msg + 2, 200u);
    rs_put_u16_le(msg + 4, 0u);
    rs_put_u16_le(msg + 6, 0u);
    msg[8] = 1u; /* visible */
    uint8_t alpha_px[16] = {
        0x10, 0x20, 0x30, 0xff,  0x40, 0x50, 0x60, 0x80,
        0x70, 0x80, 0x90, 0xff,  0xa0, 0xb0, 0xc0, 0xff,
    };
    size_t clen = build_cursor_blob(
        msg + 9u, RS_SPICE_CURSOR_FLAG_CACHE_ME, 77u,
        RS_SPICE_CURSOR_TYPE_ALPHA, 2u, 2u, 1u, 1u, alpha_px, sizeof(alpha_px));
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_INIT,
        (proven_mem_view_t){ .ptr = msg, .size = 9u + clen }) == PROVEN_OK);
    P3_ASSERT(st.visible && st.x == 100 && st.y == 200);
    P3_ASSERT(st.has_image && st.generation == 1u);
    P3_ASSERT(st.current.width == 2u && st.current.height == 2u && st.current.hot_x == 1u);
    P3_ASSERT(memcmp(st.current.bgra, alpha_px, 16u) == 0);

    /* CURSOR_SET MONO 4x1 covering all 4 (AND, XOR) bit combinations */
    uint8_t mono_data[2] = {
        0x30u, /* AND bits: 0,0,1,1 */
        0x50u, /* XOR bits: 0,1,0,1 */
    };
    rs_put_u16_le(msg + 0, 12u);
    rs_put_u16_le(msg + 2, 34u);
    msg[4] = 1u;
    clen = build_cursor_blob(
        msg + 5u, 0u, 88u,
        RS_SPICE_CURSOR_TYPE_MONO, 4u, 1u, 0u, 0u, mono_data, sizeof(mono_data));
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
    P3_ASSERT(st.generation == 2u && st.current.width == 4u && st.current.height == 1u);
    P3_ASSERT(rs_get_u32_le(st.current.bgra + 0) == 0xff000000u);  /* AND=0,XOR=0 -> black */
    P3_ASSERT(rs_get_u32_le(st.current.bgra + 4) == 0xffffffffu);  /* AND=0,XOR=1 -> white */
    P3_ASSERT(rs_get_u32_le(st.current.bgra + 8) == 0x00000000u);  /* AND=1,XOR=0 -> transparent */
    P3_ASSERT(rs_get_u32_le(st.current.bgra + 12) == 0xff000000u); /* AND=1,XOR=1 -> opaque dark */

    /* CURSOR_SET COLOR32 2x1: px0 opaque (alpha 0->ff), px1 masked out (alpha=0) */
    uint8_t color32_data[9] = {
        0x11, 0x22, 0x33, 0x00,
        0x44, 0x55, 0x66, 0xff,
        0x40, /* mask bit0=0 (opaque), bit1=1 (transparent) */
    };
    clen = build_cursor_blob(
        msg + 5u, 0u, 89u,
        RS_SPICE_CURSOR_TYPE_COLOR32, 2u, 1u, 0u, 0u, color32_data, sizeof(color32_data));
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
    P3_ASSERT(rs_get_u32_le(st.current.bgra + 0) == 0xff332211u);
    P3_ASSERT(rs_get_u32_le(st.current.bgra + 4) == 0x00000000u);

    /* Fetch cached id=77 via FROM_CACHE */
    clen = build_cursor_blob(
        msg + 5u, RS_SPICE_CURSOR_FLAG_FROM_CACHE, 77u,
        RS_SPICE_CURSOR_TYPE_ALPHA, 2u, 2u, 1u, 1u, nullptr, 0u);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
    P3_ASSERT(st.current.unique == 77u && memcmp(st.current.bgra, alpha_px, 16u) == 0);

    /* MOVE & HIDE */
    uint8_t mv[4];
    rs_put_u16_le(mv + 0, 500u);
    rs_put_u16_le(mv + 2, 600u);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_MOVE,
        (proven_mem_view_t){ .ptr = mv, .size = 4u }) == PROVEN_OK);
    P3_ASSERT(st.x == 500 && st.y == 600 && st.visible);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_HIDE, (proven_mem_view_t){ 0 }) == PROVEN_OK);
    P3_ASSERT(!st.visible);

    /* INVAL_ONE removes 77 -> FROM_CACHE fails with NOT_FOUND */
    uint8_t inv[8];
    rs_put_u64_le(inv, 77u);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_INVAL_ONE,
        (proven_mem_view_t){ .ptr = inv, .size = 8u }) == PROVEN_OK);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_ERR_NOT_FOUND);

    /* CURSOR_FLAG_NONE clears image */
    clen = build_cursor_blob(
        msg + 5u, RS_SPICE_CURSOR_FLAG_NONE, 0u, 0u, 0u, 0u, 0u, 0u, nullptr, 0u);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
    P3_ASSERT(!st.has_image);

    /* Dimension bounds rejected (w=0, w=257) */
    clen = build_cursor_blob(
        msg + 5u, 0u, 90u, RS_SPICE_CURSOR_TYPE_ALPHA, 0u, 4u, 0u, 0u, nullptr, 0u);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_ERR_INVALID_FORMAT);
    clen = build_cursor_blob(
        msg + 5u, 0u, 91u, RS_SPICE_CURSOR_TYPE_ALPHA, 257u, 1u, 0u, 0u, nullptr, 0u);
    P3_ASSERT(rs_cursor_handle_msg(
        &st, RS_SPICE_MSG_CURSOR_SET,
        (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_ERR_INVALID_FORMAT);

    /* H-14, H-15, M-16, M-17: 128-slot cursor cache, COLOR4/8/16/24, MONO 10x2 stride, MOVE gen */
    {
        uint8_t c4_data[2 + 64 + 1] = { 0 };
        c4_data[0] = 0x12u; /* idx 1, idx 2 */
        c4_data[1] = 0x30u; /* idx 3, masked out */
        c4_data[2 + 1u * 4u + 0u] = 0xAAu; c4_data[2 + 1u * 4u + 1u] = 0xBBu; c4_data[2 + 1u * 4u + 2u] = 0xCCu;
        c4_data[2 + 2u * 4u + 0u] = 0x10u; c4_data[2 + 2u * 4u + 1u] = 0x20u; c4_data[2 + 2u * 4u + 2u] = 0x30u;
        c4_data[2 + 3u * 4u + 0u] = 0x01u; c4_data[2 + 3u * 4u + 1u] = 0x02u; c4_data[2 + 3u * 4u + 2u] = 0x03u;
        c4_data[2 + 64] = 0x10u; /* pixel 3 masked (transparent) */
        clen = build_cursor_blob(msg + 5u, 0u, 200u, RS_SPICE_CURSOR_TYPE_COLOR4, 4u, 1u, 0u, 0u, c4_data, sizeof(c4_data));
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 0) == 0xffccbbaau);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 4) == 0xff302010u);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 8) == 0xff030201u);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 12) == 0x00000000u);

        uint8_t c8_data[2 + 1024 + 1] = { 0 };
        c8_data[0] = 200u;
        c8_data[1] = 201u;
        c8_data[2 + 200u * 4u + 0u] = 0x55u; c8_data[2 + 200u * 4u + 1u] = 0x66u; c8_data[2 + 200u * 4u + 2u] = 0x77u;
        c8_data[2 + 1024] = 0x40u; /* pixel 1 masked */
        clen = build_cursor_blob(msg + 5u, 0u, 201u, RS_SPICE_CURSOR_TYPE_COLOR8, 2u, 1u, 0u, 0u, c8_data, sizeof(c8_data));
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 0) == 0xff776655u);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 4) == 0x00000000u);

        uint8_t c16_data[5] = { 0 };
        rs_put_u16_le(c16_data + 0, (31u << 10) | (0u << 5) | 0u); /* pure red RGB555 */
        rs_put_u16_le(c16_data + 2, 0u);
        c16_data[4] = 0x40u; /* pixel 1 masked */
        clen = build_cursor_blob(msg + 5u, 0u, 202u, RS_SPICE_CURSOR_TYPE_COLOR16, 2u, 1u, 0u, 0u, c16_data, sizeof(c16_data));
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 0) == 0xffff0000u);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 4) == 0x00000000u);

        uint8_t c24_data[7] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x40 };
        clen = build_cursor_blob(msg + 5u, 0u, 203u, RS_SPICE_CURSOR_TYPE_COLOR24, 2u, 1u, 0u, 0u, c24_data, sizeof(c24_data));
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 0) == 0xff332211u);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 4) == 0x00000000u);

        /* MONO 10x2 uses exact 2-byte (w+7)/8 stride (total 8 bytes, not 16) */
        uint8_t mono10[8] = { 0 };
        mono10[0] = 0x00u; mono10[2] = 0xFFu; /* row0: XOR all 1 -> opaque white */
        mono10[4] = 0x80u; /* AND row1 px0=1, XOR row1 px0=1 -> opaque dark */
        mono10[6] = 0x80u;
        clen = build_cursor_blob(msg + 5u, 0u, 204u, RS_SPICE_CURSOR_TYPE_MONO, 10u, 2u, 0u, 0u, mono10, sizeof(mono10));
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 0) == 0xffffffffu);
        P3_ASSERT(rs_get_u32_le(st.current.bgra + 10u * 4u) == 0xff000000u);

        /* M-17: HIDE then MOVE increments generation */
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_HIDE, (proven_mem_view_t){ 0 }) == PROVEN_OK);
        uint64_t g_hidden = st.generation;
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_MOVE, (proven_mem_view_t){ .ptr = mv, .size = 4u }) == PROVEN_OK);
        P3_ASSERT(st.visible && st.generation == g_hidden + 1u);

        /* H-14: 128 cached cursors retained simultaneously */
        for (uint64_t uid = 1000u; uid < 1000u + RS_CURSOR_CACHE_SLOTS; ++uid) {
            clen = build_cursor_blob(msg + 5u, RS_SPICE_CURSOR_FLAG_CACHE_ME, uid,
                                     RS_SPICE_CURSOR_TYPE_ALPHA, 2u, 2u, 0u, 0u, alpha_px, sizeof(alpha_px));
            P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
        }
        clen = build_cursor_blob(msg + 5u, RS_SPICE_CURSOR_FLAG_FROM_CACHE, 1000u,
                                 RS_SPICE_CURSOR_TYPE_ALPHA, 2u, 2u, 0u, 0u, nullptr, 0u);
        P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + clen }) == PROVEN_OK);
    }

    /* INVAL_ALL and RESET */
    P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_INVAL_ALL, (proven_mem_view_t){ 0 }) == PROVEN_OK);
    P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_RESET, (proven_mem_view_t){ 0 }) == PROVEN_OK);
    P3_ASSERT(!st.visible && !st.has_image && st.cache_bytes == 0u);

    rs_cursor_destroy(&st);
    return 0;
}

static int test_profiles_roundtrip_and_privacy(void) {
    proven_allocator_t alloc = proven_heap_allocator();
    rs_profile_list_t list;
    rs_profile_list_init(&list);

    /* Parse INI containing comments, CRLF, unknown keys, and a stray password= key */
    const char *raw_ini =
        "# RubraSpice profiles\r\n"
        "[win-office]\r\n"
        "host = 10.20.30.40\r\n"
        "port = 5902\r\n"
        "tls = 1\r\n"
        "ca_path = certs\\ca.pem\r\n"
        "password = stray_secret_must_be_ignored\r\n"
        "unknown_opt = 123\r\n"
        "\r\n"
        "[linux-lab]\r\n"
        "host=spice.lab.local\r\n"
        "port=5900\r\n"
        "tls=false\r\n";

    P3_ASSERT(rs_profiles_parse(&list, proven_u8str_view_from_cstr(raw_ini)) == PROVEN_OK);
    P3_ASSERT(list.count == 2u);
    const rs_profile_t *p0 = rs_profile_list_find(&list, PROVEN_LIT("win-office"));
    P3_ASSERT(p0 != nullptr);
    P3_ASSERT(strcmp(p0->host, "10.20.30.40") == 0);
    P3_ASSERT(p0->port == 5902u && p0->use_tls);
    P3_ASSERT(strcmp(p0->ca_path, "certs\\ca.pem") == 0);

    const rs_profile_t *p1 = rs_profile_list_find(&list, PROVEN_LIT("linux-lab"));
    P3_ASSERT(p1 != nullptr && !p1->use_tls && p1->port == 5900u);

    /* Format back to INI and verify password/secret never serialized */
    proven_u8str_t formatted = { 0 };
    P3_ASSERT(rs_profiles_format(&list, alloc, &formatted) == PROVEN_OK);
    proven_u8str_view_t fv = proven_u8str_as_view(&formatted);
    P3_ASSERT(proven_u8str_view_find(fv, 0u, PROVEN_LIT("password")) == PROVEN_INDEX_NOT_FOUND);
    P3_ASSERT(proven_u8str_view_find(fv, 0u, PROVEN_LIT("stray_secret")) == PROVEN_INDEX_NOT_FOUND);

    rs_profile_list_t roundtrip;
    P3_ASSERT(rs_profiles_parse(&roundtrip, fv) == PROVEN_OK);
    P3_ASSERT(roundtrip.count == 2u);
    P3_ASSERT(strcmp(roundtrip.items[0].name, "win-office") == 0);
    P3_ASSERT(roundtrip.items[0].port == 5902u && roundtrip.items[0].use_tls);
    proven_u8str_destroy(alloc, &formatted);

    /* Add/update/remove & validation negative cases */
    rs_profile_t upd = {
        .name = "linux-lab",
        .host = "spice2.lab.local",
        .port = 5901u,
        .use_tls = true,
        .ca_path = "",
    };
    P3_ASSERT(rs_profile_list_add_or_update(&list, &upd) == PROVEN_OK);
    P3_ASSERT(list.count == 2u);
    P3_ASSERT(strcmp(rs_profile_list_find(&list, PROVEN_LIT("linux-lab"))->host, "spice2.lab.local") == 0);
    P3_ASSERT(rs_profile_list_remove(&list, PROVEN_LIT("win-office")) == PROVEN_OK);
    P3_ASSERT(list.count == 1u);
    P3_ASSERT(rs_profile_list_remove(&list, PROVEN_LIT("missing")) == PROVEN_ERR_NOT_FOUND);

    rs_profile_t bad = { .name = "bad=name", .host = "h", .port = 5900u };
    P3_ASSERT(rs_profile_validate(&bad) == PROVEN_ERR_INVALID_ARG);
    rs_profile_t bad_port = { .name = "ok", .host = "h", .port = 0u };
    P3_ASSERT(rs_profile_validate(&bad_port) == PROVEN_ERR_INVALID_ARG);
    P3_ASSERT(rs_profiles_parse(&roundtrip, PROVEN_LIT("[unclosed\nhost=a\n")) == PROVEN_ERR_INVALID_FORMAT);

    char sib[256];
    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("C:\\Tools\\rubraspice.exe"), PROVEN_LIT("rubraspice.ini"),
        sib, sizeof(sib)) == PROVEN_OK);
    P3_ASSERT(strcmp(sib, "C:\\Tools\\rubraspice.ini") == 0);

    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("D:\\Downloads\\rubraspice-0.0.3-win-x64.exe"), PROVEN_LIT("rubraspice.ini"),
        sib, sizeof(sib)) == PROVEN_OK);
    P3_ASSERT(strcmp(sib, "D:\\Downloads\\rubraspice.ini") == 0);

    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("C:\\rubraspice.exe"), PROVEN_LIT("rubraspice.ini"),
        sib, sizeof(sib)) == PROVEN_OK);
    P3_ASSERT(strcmp(sib, "C:\\rubraspice.ini") == 0);

    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("/posix/bin/rubraspice.exe"), PROVEN_LIT("rubraspice.ini"),
        sib, sizeof(sib)) == PROVEN_OK);
    P3_ASSERT(strcmp(sib, "/posix/bin/rubraspice.ini") == 0);

    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("rubraspice.exe"), PROVEN_LIT("rubraspice.ini"),
        sib, sizeof(sib)) == PROVEN_OK);
    P3_ASSERT(strcmp(sib, "rubraspice.ini") == 0);

    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT(""), PROVEN_LIT("rubraspice.ini"),
        sib, sizeof(sib)) == PROVEN_OK);
    P3_ASSERT(strcmp(sib, "rubraspice.ini") == 0);

    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("C:\\사용자\\도구\\rubraspice.exe"), PROVEN_LIT("rubraspice.ini"),
        sib, sizeof(sib)) == PROVEN_OK);
    P3_ASSERT(strcmp(sib, "C:\\사용자\\도구\\rubraspice.ini") == 0);

    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("C:\\Tools\\rubraspice.exe"), PROVEN_LIT("rubraspice.ini"),
        sib, 12u) == PROVEN_ERR_OUT_OF_BOUNDS);
    P3_ASSERT(rs_profiles_sibling_path(
        PROVEN_LIT("C:\\Tools\\rubraspice.exe"), PROVEN_LIT(""),
        sib, sizeof(sib)) == PROVEN_ERR_INVALID_ARG);

    return 0;
}

#ifdef _WIN32
static int test_win_wic_jpeg_decode(void) {
    /* Valid 2x2 baseline JPEG of uniform (R=0x20, G=0x80, B=0xd0) */
    static const uint8_t k_jpeg_2x2[634] = {
        0xffu, 0xd8u, 0xffu, 0xe0u, 0x00u, 0x10u, 0x4au, 0x46u, 0x49u, 0x46u, 0x00u, 0x01u, 0x01u, 0x00u, 0x00u, 0x01u,
        0x00u, 0x01u, 0x00u, 0x00u, 0xffu, 0xdbu, 0x00u, 0x43u, 0x00u, 0x02u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x02u,
        0x01u, 0x01u, 0x01u, 0x02u, 0x02u, 0x02u, 0x02u, 0x02u, 0x04u, 0x03u, 0x02u, 0x02u, 0x02u, 0x02u, 0x05u, 0x04u,
        0x04u, 0x03u, 0x04u, 0x06u, 0x05u, 0x06u, 0x06u, 0x06u, 0x05u, 0x06u, 0x06u, 0x06u, 0x07u, 0x09u, 0x08u, 0x06u,
        0x07u, 0x09u, 0x07u, 0x06u, 0x06u, 0x08u, 0x0bu, 0x08u, 0x09u, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x06u, 0x08u,
        0x0bu, 0x0cu, 0x0bu, 0x0au, 0x0cu, 0x09u, 0x0au, 0x0au, 0x0au, 0xffu, 0xdbu, 0x00u, 0x43u, 0x01u, 0x02u, 0x02u,
        0x02u, 0x02u, 0x02u, 0x02u, 0x05u, 0x03u, 0x03u, 0x05u, 0x0au, 0x07u, 0x06u, 0x07u, 0x0au, 0x0au, 0x0au, 0x0au,
        0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au,
        0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au,
        0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0x0au, 0xffu, 0xc0u,
        0x00u, 0x11u, 0x08u, 0x00u, 0x02u, 0x00u, 0x02u, 0x03u, 0x01u, 0x22u, 0x00u, 0x02u, 0x11u, 0x01u, 0x03u, 0x11u,
        0x01u, 0xffu, 0xc4u, 0x00u, 0x1fu, 0x00u, 0x00u, 0x01u, 0x05u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u, 0x07u, 0x08u, 0x09u,
        0x0au, 0x0bu, 0xffu, 0xc4u, 0x00u, 0xb5u, 0x10u, 0x00u, 0x02u, 0x01u, 0x03u, 0x03u, 0x02u, 0x04u, 0x03u, 0x05u,
        0x05u, 0x04u, 0x04u, 0x00u, 0x00u, 0x01u, 0x7du, 0x01u, 0x02u, 0x03u, 0x00u, 0x04u, 0x11u, 0x05u, 0x12u, 0x21u,
        0x31u, 0x41u, 0x06u, 0x13u, 0x51u, 0x61u, 0x07u, 0x22u, 0x71u, 0x14u, 0x32u, 0x81u, 0x91u, 0xa1u, 0x08u, 0x23u,
        0x42u, 0xb1u, 0xc1u, 0x15u, 0x52u, 0xd1u, 0xf0u, 0x24u, 0x33u, 0x62u, 0x72u, 0x82u, 0x09u, 0x0au, 0x16u, 0x17u,
        0x18u, 0x19u, 0x1au, 0x25u, 0x26u, 0x27u, 0x28u, 0x29u, 0x2au, 0x34u, 0x35u, 0x36u, 0x37u, 0x38u, 0x39u, 0x3au,
        0x43u, 0x44u, 0x45u, 0x46u, 0x47u, 0x48u, 0x49u, 0x4au, 0x53u, 0x54u, 0x55u, 0x56u, 0x57u, 0x58u, 0x59u, 0x5au,
        0x63u, 0x64u, 0x65u, 0x66u, 0x67u, 0x68u, 0x69u, 0x6au, 0x73u, 0x74u, 0x75u, 0x76u, 0x77u, 0x78u, 0x79u, 0x7au,
        0x83u, 0x84u, 0x85u, 0x86u, 0x87u, 0x88u, 0x89u, 0x8au, 0x92u, 0x93u, 0x94u, 0x95u, 0x96u, 0x97u, 0x98u, 0x99u,
        0x9au, 0xa2u, 0xa3u, 0xa4u, 0xa5u, 0xa6u, 0xa7u, 0xa8u, 0xa9u, 0xaau, 0xb2u, 0xb3u, 0xb4u, 0xb5u, 0xb6u, 0xb7u,
        0xb8u, 0xb9u, 0xbau, 0xc2u, 0xc3u, 0xc4u, 0xc5u, 0xc6u, 0xc7u, 0xc8u, 0xc9u, 0xcau, 0xd2u, 0xd3u, 0xd4u, 0xd5u,
        0xd6u, 0xd7u, 0xd8u, 0xd9u, 0xdau, 0xe1u, 0xe2u, 0xe3u, 0xe4u, 0xe5u, 0xe6u, 0xe7u, 0xe8u, 0xe9u, 0xeau, 0xf1u,
        0xf2u, 0xf3u, 0xf4u, 0xf5u, 0xf6u, 0xf7u, 0xf8u, 0xf9u, 0xfau, 0xffu, 0xc4u, 0x00u, 0x1fu, 0x01u, 0x00u, 0x03u,
        0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u,
        0x02u, 0x03u, 0x04u, 0x05u, 0x06u, 0x07u, 0x08u, 0x09u, 0x0au, 0x0bu, 0xffu, 0xc4u, 0x00u, 0xb5u, 0x11u, 0x00u,
        0x02u, 0x01u, 0x02u, 0x04u, 0x04u, 0x03u, 0x04u, 0x07u, 0x05u, 0x04u, 0x04u, 0x00u, 0x01u, 0x02u, 0x77u, 0x00u,
        0x01u, 0x02u, 0x03u, 0x11u, 0x04u, 0x05u, 0x21u, 0x31u, 0x06u, 0x12u, 0x41u, 0x51u, 0x07u, 0x61u, 0x71u, 0x13u,
        0x22u, 0x32u, 0x81u, 0x08u, 0x14u, 0x42u, 0x91u, 0xa1u, 0xb1u, 0xc1u, 0x09u, 0x23u, 0x33u, 0x52u, 0xf0u, 0x15u,
        0x62u, 0x72u, 0xd1u, 0x0au, 0x16u, 0x24u, 0x34u, 0xe1u, 0x25u, 0xf1u, 0x17u, 0x18u, 0x19u, 0x1au, 0x26u, 0x27u,
        0x28u, 0x29u, 0x2au, 0x35u, 0x36u, 0x37u, 0x38u, 0x39u, 0x3au, 0x43u, 0x44u, 0x45u, 0x46u, 0x47u, 0x48u, 0x49u,
        0x4au, 0x53u, 0x54u, 0x55u, 0x56u, 0x57u, 0x58u, 0x59u, 0x5au, 0x63u, 0x64u, 0x65u, 0x66u, 0x67u, 0x68u, 0x69u,
        0x6au, 0x73u, 0x74u, 0x75u, 0x76u, 0x77u, 0x78u, 0x79u, 0x7au, 0x82u, 0x83u, 0x84u, 0x85u, 0x86u, 0x87u, 0x88u,
        0x89u, 0x8au, 0x92u, 0x93u, 0x94u, 0x95u, 0x96u, 0x97u, 0x98u, 0x99u, 0x9au, 0xa2u, 0xa3u, 0xa4u, 0xa5u, 0xa6u,
        0xa7u, 0xa8u, 0xa9u, 0xaau, 0xb2u, 0xb3u, 0xb4u, 0xb5u, 0xb6u, 0xb7u, 0xb8u, 0xb9u, 0xbau, 0xc2u, 0xc3u, 0xc4u,
        0xc5u, 0xc6u, 0xc7u, 0xc8u, 0xc9u, 0xcau, 0xd2u, 0xd3u, 0xd4u, 0xd5u, 0xd6u, 0xd7u, 0xd8u, 0xd9u, 0xdau, 0xe2u,
        0xe3u, 0xe4u, 0xe5u, 0xe6u, 0xe7u, 0xe8u, 0xe9u, 0xeau, 0xf2u, 0xf3u, 0xf4u, 0xf5u, 0xf6u, 0xf7u, 0xf8u, 0xf9u,
        0xfau, 0xffu, 0xdau, 0x00u, 0x0cu, 0x03u, 0x01u, 0x00u, 0x02u, 0x11u, 0x03u, 0x11u, 0x00u, 0x3fu, 0x00u, 0xf2u,
        0xfau, 0x28u, 0xa2u, 0xbfu, 0xb8u, 0x0fu, 0xe2u, 0x33u, 0xffu, 0xd9u,
    };

    rs_win_codec_ctx_t *codec = nullptr;
    P3_ASSERT(rs_win_codec_create(&codec) == PROVEN_OK);
    P3_ASSERT(codec != nullptr);

    uint8_t bgra[16] = { 0 };
    P3_ASSERT(rs_win_decode_jpeg(
        codec, (proven_mem_view_t){ .ptr = k_jpeg_2x2, .size = sizeof(k_jpeg_2x2) },
        2u, 2u, bgra, sizeof(bgra)) == PROVEN_OK);
    /* B (~0xd0) > G (~0x80) > R (~0x20), alpha = 0xff */
    P3_ASSERT(bgra[0] > 180u && bgra[1] > 100u && bgra[1] < 160u && bgra[2] < 60u && bgra[3] == 255u);

    /* Dimension mismatch rejected by WIC GetSize */
    uint8_t bgra64[64] = { 0 };
    P3_ASSERT(rs_win_decode_jpeg(
        codec, (proven_mem_view_t){ .ptr = k_jpeg_2x2, .size = sizeof(k_jpeg_2x2) },
        4u, 4u, bgra64, sizeof(bgra64)) == PROVEN_ERR_INVALID_FORMAT);

    rs_win_codec_destroy(codec);
    return 0;
}
#endif

#ifdef _WIN32
/* Decode real H.264 / VP8 / VP9 frames (one per STREAM_DATA, as SPICE sends
 * them) through Media Foundation. A codec without a decoder on this PC is
 * reported and skipped; one the probe announces must decode. */
static int p3_decode_sample(
    rs_win_codec_ctx_t *codec, uint32_t stream_id, uint8_t codec_type,
    const rs_vid_sample_frame_t *frames, size_t n) {
    static uint8_t bgra[RS_VID_SAMPLE_W * RS_VID_SAMPLE_H * 4u];
    size_t ok = 0u;
    for (size_t i = 0u; i < n; ++i) {
        memset(bgra, 0, sizeof(bgra));
        proven_err_t err = rs_win_decode_video(
            codec, stream_id, codec_type,
            (proven_mem_view_t){ .ptr = frames[i].data, .size = frames[i].size },
            RS_VID_SAMPLE_W, RS_VID_SAMPLE_H, bgra, sizeof(bgra));
        printf("  %s frame %zu: %s\n", rs_video_codec_name(codec_type), i, proven_err_name(err));
        if (err == PROVEN_ERR_AGAIN) continue;
        P3_ASSERT(err == PROVEN_OK);
        /* Centre pixel ~ (B,G,R) = (0xC0,0x40,0x20) after YUV round trip. */
        const uint8_t *px = bgra + ((size_t)(RS_VID_SAMPLE_H / 2u) * RS_VID_SAMPLE_W + RS_VID_SAMPLE_W / 2u) * 4u;
        printf("  %s centre BGRA = %02x %02x %02x %02x\n", rs_video_codec_name(codec_type), px[0], px[1], px[2], px[3]);
        P3_ASSERT(px[0] > 0xa8u && px[1] > 0x28u && px[1] < 0x58u && px[2] < 0x38u && px[3] == 0xffu);
        ++ok;
    }
    P3_ASSERT(ok >= 1u);
    return 0;
}

static bool p3_near(const uint8_t *bgra, int r, int g, int b) {
    return abs(bgra[2] - r) <= 6 && abs(bgra[1] - g) <= 6 && abs(bgra[0] - b) <= 6;
}

/* The GPU converter alone: the same green as BT.601 (576 lines) and BT.709 (592 lines). */
static int test_win_nv12_gpu_matrix(void) {
    rs_win_d3d11_nv12_conv_t *conv = rs_win_d3d11_nv12_create(proven_heap_allocator());
    if (conv == nullptr) {
        printf("  NV12 on the GPU: no hardware device here, skipped\n");
        return 0;
    }
    static const struct { uint32_t h; uint8_t y, u, v; } k[] = { { 576u, 124u, 81u, 69u }, { 592u, 142u, 74u, 64u } };
    enum { GW = 64u, GH = 592u };
    static uint8_t nv12[GW * GH * 3u / 2u], out[GW * GH * 4u];
    for (size_t i = 0u; i < 2u; ++i) {
        size_t yn = (size_t)GW * k[i].h;
        memset(nv12, k[i].y, yn);
        for (size_t j = 0u; j < yn / 2u; j += 2u) { nv12[yn + j] = k[i].u; nv12[yn + j + 1u] = k[i].v; }
        P3_ASSERT(rs_win_d3d11_nv12_to_bgra(conv, nv12, yn * 3u / 2u, GW, k[i].h, GW, k[i].h, out));
        const uint8_t *px = out + (yn / 2u + 32u) * 4u;
        printf("  NV12 on the GPU, %u lines: %02x%02x%02x\n", (unsigned)k[i].h, px[2], px[1], px[0]);
        P3_ASSERT(p3_near(px, 0x20, 0xc0, 0x20));
    }
    rs_win_d3d11_nv12_destroy(conv);
    return 0;
}

static int test_win_mf_video_decode(void) {
    uint32_t mask = rs_win_codec_probe_video_decoders();
    char txt[96];
    printf("  Media Foundation video decoders: %s\n", rs_video_mask_text(mask, txt, sizeof(txt)));
    rs_win_codec_ctx_t *codec = nullptr;
    P3_ASSERT(rs_win_codec_create(&codec) == PROVEN_OK && codec != nullptr);
    static const struct {
        uint8_t codec;
        const rs_vid_sample_frame_t *frames;
        size_t n;
    } k_cases[] = {
        { RS_SPICE_VIDEO_CODEC_H264, k_vid_h264, sizeof(k_vid_h264) / sizeof(k_vid_h264[0]) },
        { RS_SPICE_VIDEO_CODEC_VP8, k_vid_vp8, sizeof(k_vid_vp8) / sizeof(k_vid_vp8[0]) },
        { RS_SPICE_VIDEO_CODEC_VP9, k_vid_vp9, sizeof(k_vid_vp9) / sizeof(k_vid_vp9[0]) },
        { RS_SPICE_VIDEO_CODEC_H265, k_vid_h265, sizeof(k_vid_h265) / sizeof(k_vid_h265[0]) },
    };
    for (size_t i = 0u; i < sizeof(k_cases) / sizeof(k_cases[0]); ++i) {
        if ((mask & RS_VIDEO_BIT(k_cases[i].codec)) == 0u) {
            printf("  %s: no decoder on this PC, skipped\n", rs_video_codec_name(k_cases[i].codec));
            continue;
        }
        if (p3_decode_sample(codec, 100u + (uint32_t)i, k_cases[i].codec, k_cases[i].frames, k_cases[i].n) != 0) {
            rs_win_codec_destroy(codec);
            return 1;
        }
        uint8_t nc = 0u;
        char name[128];
        P3_ASSERT(rs_win_codec_take_decoder_note(codec, &nc, name, sizeof(name)) && nc == k_cases[i].codec);
        printf("  %s decoder: %s\n", rs_video_codec_name(nc), name);
    }
    if ((mask & RS_VIDEO_BIT(RS_SPICE_VIDEO_CODEC_VP8)) != 0u) {   /* above 576 lines: BT.709 */
        static uint8_t hd[RS_VID_HD_W * RS_VID_HD_H * 4u];
        proven_err_t err = PROVEN_ERR_AGAIN;
        for (int i = 0; i < 3 && err == PROVEN_ERR_AGAIN; ++i) {
            err = rs_win_decode_video(codec, 120u, RS_SPICE_VIDEO_CODEC_VP8,
                                      (proven_mem_view_t){ .ptr = k_vid_vp8_hd, .size = sizeof(k_vid_vp8_hd) },
                                      RS_VID_HD_W, RS_VID_HD_H, hd, sizeof(hd));
        }
        const uint8_t *px = hd + sizeof(hd) / 2u + 64u * 4u;
        printf("  VP8 592 lines: %s, green 20c020 comes back as %02x%02x%02x\n", proven_err_name(err), px[2], px[1], px[0]);
        P3_ASSERT(err == PROVEN_OK && p3_near(px, 0x20, 0xc0, 0x20));
    }
    rs_win_codec_destroy(codec);
    return 0;
}
#endif

static int test_mouse_mode_capture_policy(void) {
    /* Never clip cursor in client (absolute) mode, unknown (0), or invalid modes. */
    P3_ASSERT(!rs_inputs_should_clip_cursor(true, RS_SPICE_MOUSE_MODE_CLIENT, true, false));
    P3_ASSERT(!rs_inputs_should_clip_cursor(true, 0u, true, false));
    P3_ASSERT(!rs_inputs_should_clip_cursor(true, 3u, true, false));

    /* Clip cursor only in server (relative) mode while captured, active, and not minimized. */
    P3_ASSERT(rs_inputs_should_clip_cursor(true, RS_SPICE_MOUSE_MODE_SERVER, true, false));
    P3_ASSERT(!rs_inputs_should_clip_cursor(false, RS_SPICE_MOUSE_MODE_SERVER, true, false));
    P3_ASSERT(!rs_inputs_should_clip_cursor(true, RS_SPICE_MOUSE_MODE_SERVER, false, false));
    P3_ASSERT(!rs_inputs_should_clip_cursor(true, RS_SPICE_MOUSE_MODE_SERVER, true, true));

    /* Client mouse upgrade request gating. */
    P3_ASSERT(!rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER | RS_SPICE_MOUSE_MODE_CLIENT,
        RS_SPICE_MOUSE_MODE_SERVER, nullptr));

    bool req_sent = true;
    P3_ASSERT(!rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER | RS_SPICE_MOUSE_MODE_CLIENT,
        RS_SPICE_MOUSE_MODE_CLIENT, &req_sent));
    P3_ASSERT(!req_sent);

    req_sent = true;
    P3_ASSERT(!rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER,
        RS_SPICE_MOUSE_MODE_SERVER, &req_sent));
    P3_ASSERT(!req_sent);

    /* Advertised client mode while in server mode requests once, no retry loop. */
    P3_ASSERT(rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER | RS_SPICE_MOUSE_MODE_CLIENT,
        RS_SPICE_MOUSE_MODE_SERVER, &req_sent));
    P3_ASSERT(req_sent);
    P3_ASSERT(!rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER | RS_SPICE_MOUSE_MODE_CLIENT,
        RS_SPICE_MOUSE_MODE_SERVER, &req_sent));
    P3_ASSERT(req_sent);

    /* Switching to client mode clears req_sent; dropping to server-only and re-advertising requests once again. */
    P3_ASSERT(!rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER | RS_SPICE_MOUSE_MODE_CLIENT,
        RS_SPICE_MOUSE_MODE_CLIENT, &req_sent));
    P3_ASSERT(!req_sent);
    P3_ASSERT(!rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER,
        RS_SPICE_MOUSE_MODE_SERVER, &req_sent));
    P3_ASSERT(!req_sent);
    P3_ASSERT(rs_inputs_should_request_client_mouse(
        RS_SPICE_MOUSE_MODE_SERVER | RS_SPICE_MOUSE_MODE_CLIENT,
        RS_SPICE_MOUSE_MODE_SERVER, &req_sent));
    P3_ASSERT(req_sent);

    return 0;
}

/* Layouts from upstream spice.proto: `flags16 mouse_mode`, two in MAIN_MOUSE_MODE, one in the request. */
static int test_mouse_mode_wire_and_motion_merge(void) {
    const uint8_t msg[4] = { 0x03u, 0x00u, 0x02u, 0x00u };
    uint32_t sup = 9u, cur = 9u;
    P3_ASSERT(rs_inputs_parse_mouse_mode((proven_mem_view_t){ .ptr = msg, .size = 4u }, &sup, &cur) == PROVEN_OK);
    P3_ASSERT(sup == (RS_SPICE_MOUSE_MODE_SERVER | RS_SPICE_MOUSE_MODE_CLIENT) && cur == RS_SPICE_MOUSE_MODE_CLIENT);
    P3_ASSERT(rs_inputs_parse_mouse_mode((proven_mem_view_t){ .ptr = msg, .size = 3u }, &sup, &cur) ==
              PROVEN_ERR_INVALID_FORMAT);
    uint8_t req[2] = { 0xffu, 0xffu };
    rs_inputs_encode_mouse_mode_request(RS_SPICE_MOUSE_MODE_CLIENT, req);
    P3_ASSERT(req[0] == 0x02u && req[1] == 0x00u);

    int32_t dx = 5, dy = -7;
    P3_ASSERT(rs_inputs_merge_motion(&dx, &dy, -9, 3) && dx == -4 && dy == -4);
    dx = INT32_MAX;
    P3_ASSERT(!rs_inputs_merge_motion(&dx, &dy, 1, 1) && dx == INT32_MAX && dy == -4);
    dy = INT32_MIN;
    P3_ASSERT(!rs_inputs_merge_motion(&dx, &dy, 0, -1) && dy == INT32_MIN);
    return 0;
}

static proven_err_t cursor_set(rs_cursor_state_t *st, uint16_t flags, uint64_t id, uint16_t dim, uint8_t *msg) {
    static uint8_t px[RS_CURSOR_MAX_DIM * RS_CURSOR_MAX_DIM * 4u];
    size_t n = (flags & RS_SPICE_CURSOR_FLAG_FROM_CACHE) != 0u ? 0u : (size_t)dim * dim * 4u;
    memset(msg, 0, 5u);
    size_t len = build_cursor_blob(msg + 5u, flags, id, RS_SPICE_CURSOR_TYPE_ALPHA, dim, dim, 0u, 0u, px, n);
    return rs_cursor_handle_msg(st, RS_SPICE_MSG_CURSOR_SET, (proven_mem_view_t){ .ptr = msg, .size = 5u + len });
}

/* Plays spice-server's side: 256 cursors counted by number, the least recently used dropped with INVAL_ONE. */
static int test_cursor_cache_follows_server(void) {
    enum { SERVER_CURSORS = 256u, ARROW = 1u };
    proven_allocator_t alloc = proven_heap_allocator();
    static uint8_t msg[5u + 19u + RS_CURSOR_MAX_DIM * RS_CURSOR_MAX_DIM * 4u];
    static rs_cursor_state_t st;

    /* The arrow stays in use while thousands of others come and go; once small, once at the largest size. */
    for (int round = 0; round < 2; ++round) {
        uint16_t dim = round == 0 ? 2u : (uint16_t)RS_CURSOR_MAX_DIM;
        uint64_t last = round == 0 ? 3000u : 700u;
        rs_cursor_init(&st, alloc);
        P3_ASSERT(cursor_set(&st, RS_SPICE_CURSOR_FLAG_CACHE_ME, ARROW, dim, msg) == PROVEN_OK);
        for (uint64_t id = 2u; id <= last; ++id) {
            P3_ASSERT(cursor_set(&st, RS_SPICE_CURSOR_FLAG_CACHE_ME, id, dim, msg) == PROVEN_OK);
            if (id > SERVER_CURSORS) {
                uint8_t gone[8];
                rs_put_u64_le(gone, id - SERVER_CURSORS + 1u);
                P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_INVAL_ONE,
                                               (proven_mem_view_t){ .ptr = gone, .size = 8u }) == PROVEN_OK);
            }
            P3_ASSERT(cursor_set(&st, RS_SPICE_CURSOR_FLAG_FROM_CACHE, ARROW, dim, msg) == PROVEN_OK);
        }
        P3_ASSERT(cursor_set(&st, RS_SPICE_CURSOR_FLAG_FROM_CACHE, last - 200u, dim, msg) == PROVEN_OK);
        P3_ASSERT(cursor_set(&st, RS_SPICE_CURSOR_FLAG_FROM_CACHE, 3u, dim, msg) == PROVEN_ERR_NOT_FOUND);
        rs_cursor_destroy(&st);
    }

    /* A server that never drops any: bounded, and the one in use still stays. */
    rs_cursor_init(&st, alloc);
    for (uint64_t id = 1u; id <= 2000u; ++id) {
        P3_ASSERT(cursor_set(&st, RS_SPICE_CURSOR_FLAG_CACHE_ME, id, 2u, msg) == PROVEN_OK);
        P3_ASSERT(cursor_set(&st, RS_SPICE_CURSOR_FLAG_FROM_CACHE, ARROW, 2u, msg) == PROVEN_OK);
    }
    P3_ASSERT(st.cache_bytes == (size_t)RS_CURSOR_CACHE_SLOTS * 16u);

    /* CURSOR_INIT starts an empty cache on both sides. */
    memset(msg, 0, 9u);
    size_t n = build_cursor_blob(msg + 9u, RS_SPICE_CURSOR_FLAG_NONE, 0u, 0u, 0u, 0u, 0u, 0u, nullptr, 0u);
    P3_ASSERT(rs_cursor_handle_msg(&st, RS_SPICE_MSG_CURSOR_INIT,
                                   (proven_mem_view_t){ .ptr = msg, .size = 9u + n }) == PROVEN_OK);
    P3_ASSERT(st.cache_bytes == 0u);
    rs_cursor_destroy(&st);
    return 0;
}

int test_p3_run_all(void) {
    if (test_mouse_mode_wire_and_motion_merge() != 0) return 1;
    if (test_cursor_cache_follows_server() != 0) return 1;
    if (test_inputs_wire_scancodes_and_tracker() != 0) return 1;
    if (test_mouse_mode_capture_policy() != 0) return 1;
    if (test_cursor_decode_cache_and_bounds() != 0) return 1;
    if (test_profiles_roundtrip_and_privacy() != 0) return 1;
#ifdef _WIN32
    if (test_win_wic_jpeg_decode() != 0) return 1;
    if (test_win_nv12_gpu_matrix() != 0) return 1;
    if (test_win_mf_video_decode() != 0) return 1;
#endif
    printf("rubraspice test_p3: all Inputs, Cursor, and Profiles tests passed\n");
    return 0;
}

static int parse_env_file_p3(
    char *host, size_t host_cap,
    uint16_t *out_port,
    char *pw, size_t pw_cap) {
    FILE *f = fopen("secrets/spice-test.env", "rb");
    if (!f) return 1;
    host[0] = '\0';
    pw[0] = '\0';
    *out_port = 0;

    char line[256];
    while (fgets(line, (int)sizeof(line), f) != nullptr) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (strncmp(line, "SPICE_HOST=", 11) == 0) {
            size_t vlen = strlen(line + 11);
            if (vlen >= host_cap) { fclose(f); return 1; }
            memcpy(host, line + 11, vlen + 1u);
        } else if (strncmp(line, "SPICE_PORT=", 11) == 0) {
            long p = strtol(line + 11, nullptr, 10);
            if (p > 0 && p <= 65535) *out_port = (uint16_t)p;
        } else if (strncmp(line, "SPICE_PASSWORD=", 15) == 0) {
            size_t vlen = strlen(line + 15);
            if (vlen >= pw_cap) { fclose(f); return 1; }
            memcpy(pw, line + 15, vlen + 1u);
        }
    }
    fclose(f);
    return (host[0] != '\0' && *out_port != 0 && pw[0] != '\0') ? 0 : 1;
}

typedef struct {
    rs_spice_channel_t main_ch;
    rs_spice_channel_t disp_ch;
    rs_spice_channel_t cur_ch;
    rs_spice_channel_t inp_ch;
    rs_display_state_t disp;
    rs_cursor_state_t  cursor;
    rs_inputs_state_t  inputs;
    uint64_t           main_msgs;
    uint64_t           disp_msgs;
    uint64_t           cur_msgs;
    uint64_t           inp_msgs;
} p3_live_sess_t;

static void p3_live_sess_close(p3_live_sess_t *s) {
    rs_cursor_destroy(&s->cursor);
    rs_display_destroy(&s->disp);
    rs_spice_channel_close(&s->inp_ch);
    rs_spice_channel_close(&s->cur_ch);
    rs_spice_channel_close(&s->disp_ch);
    rs_spice_channel_close(&s->main_ch);
}

/* Non-null: the live soak connects every channel through this tunnel (--live-wg ... spice). */
static rs_tunnel_t *p3_live_tunnel;

void test_p3_live_set_tunnel(rs_tunnel_t *t) {
    p3_live_tunnel = t;
}

static int p3_live_sess_connect(
    proven_allocator_t alloc,
    const char *host,
    uint16_t port,
    const char *pw,
    p3_live_sess_t *s) {
    memset(s, 0, sizeof(*s));
    rs_display_init(&s->disp, alloc, 64u * 1024u * 1024u);
    rs_cursor_init(&s->cursor, alloc);
    rs_inputs_state_init(&s->inputs);

    rs_spice_connect_options_t opt_main = {
        .host = proven_u8str_view_from_cstr(host),
        .port = port,
        .password = proven_u8str_view_from_cstr(pw),
        .connection_id = 0u,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0u,
        .timeout_ms = 5000u,
        .use_tls = false,
        .allow_insecure_plaintext = true,
        .tunnel = p3_live_tunnel,
    };

    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    P3_ASSERT(rs_spice_channel_connect(alloc, &opt_main, &s->main_ch, &lerr) == PROVEN_OK);

    rs_spice_main_init_t minit = { 0 };
    proven_net_deadline_t dl = proven_net_deadline_in(5000);
    for (int step = 0; step < 16; ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        P3_ASSERT(rs_spice_channel_read_msg(&s->main_ch, alloc, dl, &hdr, &body) == PROVEN_OK);
        bool handled = false;
        P3_ASSERT(rs_spice_channel_handle_common(
            &s->main_ch, &hdr, proven_mem_view_from_owned(body), dl, &handled) == PROVEN_OK);
        if (!handled && hdr.type == RS_SPICE_MSG_MAIN_INIT) {
            P3_ASSERT(rs_spice_parse_main_init(proven_mem_view_from_owned(body), &minit) == PROVEN_OK);
            if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
            break;
        }
        if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
    }
    P3_ASSERT(minit.session_id != 0u);

    rs_spice_connect_options_t opt_disp = opt_main;
    opt_disp.connection_id = minit.session_id;
    opt_disp.channel_type = RS_SPICE_CH_DISPLAY;
    opt_disp.channel_caps = (1u << RS_SPICE_DISPLAY_CAP_LZ4_COMPRESSION)
                          | (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION);
    P3_ASSERT(rs_spice_channel_connect(alloc, &opt_disp, &s->disp_ch, &lerr) == PROVEN_OK);

    rs_spice_connect_options_t opt_cur = opt_main;
    opt_cur.connection_id = minit.session_id;
    opt_cur.channel_type = RS_SPICE_CH_CURSOR;
    P3_ASSERT(rs_spice_channel_connect(alloc, &opt_cur, &s->cur_ch, &lerr) == PROVEN_OK);

    rs_spice_connect_options_t opt_inp = opt_main;
    opt_inp.connection_id = minit.session_id;
    opt_inp.channel_type = RS_SPICE_CH_INPUTS;
    P3_ASSERT(rs_spice_channel_connect(alloc, &opt_inp, &s->inp_ch, &lerr) == PROVEN_OK);

    proven_net_deadline_t disp_dl = proven_net_deadline_in(4000);
    if ((s->disp_ch.channel_caps & (1u << RS_SPICE_DISPLAY_CAP_PREF_COMPRESSION)) != 0u) {
        P3_ASSERT(rs_spice_display_send_preferred_compression(
            &s->disp_ch, RS_SPICE_IMAGE_COMPRESSION_LZ, disp_dl) == PROVEN_OK);
    }
    P3_ASSERT(rs_spice_display_send_init(
        &s->disp_ch, 0u, 16u * 1024u * 1024u, 0u, 8u * 1024u * 1024u, disp_dl) == PROVEN_OK);
    return 0;
}

static int p3_live_poll_for(
    proven_allocator_t alloc,
    p3_live_sess_t *s,
    uint64_t duration_ms,
    bool progress) {
    proven_time_t t0 = proven_time_monotonic_now();
    proven_time_t next_report = t0 + (proven_time_t)30 * 1000000000LL;
    proven_time_t t_end = t0 + (proven_time_t)duration_ms * 1000000LL;

    while (proven_time_monotonic_now() < t_end) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        proven_err_t err;

        for (int burst = 0; burst < 8; ++burst) {
            err = rs_spice_channel_poll_msg(&s->disp_ch, alloc, 10u, 4000u, &hdr, &body);
            if (err == PROVEN_ERR_AGAIN) break;
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak disp poll err=%d\n", (int)err);
                return 1;
            }
            ++s->disp_msgs;
            bool handled = false;
            err = rs_spice_channel_handle_common(
                &s->disp_ch, &hdr, proven_mem_view_from_owned(body), proven_net_deadline_in(4000), &handled);
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak disp common err=%d\n", (int)err);
                if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
                return 1;
            }
            if (!handled) {
                err = rs_display_handle_msg(&s->disp, hdr.type, proven_mem_view_from_owned(body));
                if (!proven_is_ok(err)) {
                    fprintf(stderr, "live-soak disp error=%d msg_type=%u size=%u\n",
                            (int)err, (unsigned)hdr.type, (unsigned)hdr.size);
                    if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
                    return 1;
                }
            }
            if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
        }

        for (int burst = 0; burst < 4; ++burst) {
            err = rs_spice_channel_poll_msg(&s->cur_ch, alloc, 10u, 2000u, &hdr, &body);
            if (err == PROVEN_ERR_AGAIN) break;
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak cur poll err=%d\n", (int)err);
                return 1;
            }
            ++s->cur_msgs;
            bool handled = false;
            err = rs_spice_channel_handle_common(
                &s->cur_ch, &hdr, proven_mem_view_from_owned(body), proven_net_deadline_in(2000), &handled);
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak cur common err=%d\n", (int)err);
                if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
                return 1;
            }
            if (!handled) {
                err = rs_cursor_handle_msg(&s->cursor, hdr.type, proven_mem_view_from_owned(body));
                if (!proven_is_ok(err)) {
                    fprintf(stderr, "live-soak cursor error=%d msg_type=%u size=%u\n",
                            (int)err, (unsigned)hdr.type, (unsigned)hdr.size);
                    if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
                    return 1;
                }
            }
            if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
        }

        for (int burst = 0; burst < 4; ++burst) {
            err = rs_spice_channel_poll_msg(&s->inp_ch, alloc, 10u, 2000u, &hdr, &body);
            if (err == PROVEN_ERR_AGAIN) break;
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak inp poll err=%d\n", (int)err);
                return 1;
            }
            ++s->inp_msgs;
            bool handled = false;
            err = rs_spice_channel_handle_common(
                &s->inp_ch, &hdr, proven_mem_view_from_owned(body), proven_net_deadline_in(2000), &handled);
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak inp common err=%d\n", (int)err);
                if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
                return 1;
            }
            if (!handled) {
                err = rs_inputs_handle_msg(&s->inputs, hdr.type, proven_mem_view_from_owned(body));
                if (!proven_is_ok(err)) {
                    fprintf(stderr, "live-soak inp handle err=%d type=%u size=%u\n",
                            (int)err, (unsigned)hdr.type, (unsigned)hdr.size);
                    if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
                    return 1;
                }
            }
            if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
        }

        err = rs_spice_channel_poll_msg(&s->main_ch, alloc, 10u, 2000u, &hdr, &body);
        if (err != PROVEN_ERR_AGAIN) {
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak main poll err=%d\n", (int)err);
                return 1;
            }
            ++s->main_msgs;
            bool handled = false;
            err = rs_spice_channel_handle_common(
                &s->main_ch, &hdr, proven_mem_view_from_owned(body), proven_net_deadline_in(2000), &handled);
            if (body.size > 0u) alloc.free_fn(alloc.ctx, body.ptr);
            if (!proven_is_ok(err)) {
                fprintf(stderr, "live-soak main common err=%d\n", (int)err);
                return 1;
            }
        }

        if (progress) {
            proven_time_t now = proven_time_monotonic_now();
            if (now >= next_report) {
                unsigned long sec = (unsigned long)((now - t0) / 1000000000LL);
                printf("live-soak progress: %lus main=%llu disp=%llu cur=%llu inp=%llu surf=%llu draw=%llu\n",
                       sec,
                       (unsigned long long)s->main_msgs, (unsigned long long)s->disp_msgs,
                       (unsigned long long)s->cur_msgs, (unsigned long long)s->inp_msgs,
                       (unsigned long long)s->disp.stats.surface_creates,
                       (unsigned long long)s->disp.stats.draw_copy);
                fflush(stdout);
                next_report = now + (proven_time_t)30 * 1000000000LL;
            }
        }
    }
    return 0;
}

int test_p3_run_live_soak(uint32_t duration_sec) {
    char host[128];
    char pw[128];
    uint16_t port = 0;
    if (parse_env_file_p3(host, sizeof(host), &port, pw, sizeof(pw)) != 0) {
        fprintf(stderr, "live-soak: failed to read secrets/spice-test.env\n");
        return 1;
    }

    uint32_t secs = (duration_sec == 0u) ? 8u : duration_sec;
    proven_allocator_t alloc = proven_heap_allocator();
    p3_live_sess_t s = { 0 };
    if (p3_live_sess_connect(alloc, host, port, pw, &s) != 0) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw, .size = sizeof(pw) });
        p3_live_sess_close(&s);
        return 1;
    }

    int soak_ok = p3_live_poll_for(alloc, &s, (uint64_t)secs * 1000u, secs >= 30u);
    rs_display_stats_t dstats = s.disp.stats;
    int disp_marked_snap = s.disp.marked ? 1 : 0;
    int inp_init_snap = s.inputs.initialized ? 1 : 0;
    uint64_t cursor_gen_snap = s.cursor.generation;
    uint64_t main_msgs = s.main_msgs, disp_msgs = s.disp_msgs;
    uint64_t cur_msgs = s.cur_msgs, inp_msgs = s.inp_msgs;
    p3_live_sess_close(&s);

    printf("live-soak summary (%us): main=%llu disp=%llu cur=%llu inp=%llu surf=%llu draw=%llu marked=%d inp_init=%d cursor_gen=%llu\n",
           (unsigned)secs,
           (unsigned long long)main_msgs, (unsigned long long)disp_msgs,
           (unsigned long long)cur_msgs, (unsigned long long)inp_msgs,
           (unsigned long long)dstats.surface_creates,
           (unsigned long long)dstats.draw_copy,
           disp_marked_snap, inp_init_snap,
           (unsigned long long)cursor_gen_snap);

    /* Clean reconnect check after disconnect */
    int reconn_ok = 1;
    if (soak_ok == 0) {
        p3_live_sess_t s2 = { 0 };
        reconn_ok = p3_live_sess_connect(alloc, host, port, pw, &s2);
        if (reconn_ok == 0) {
            reconn_ok = p3_live_poll_for(alloc, &s2, 3000u, false);
        }
        int m2 = s2.disp.marked ? 1 : 0;
        int i2 = s2.inputs.initialized ? 1 : 0;
        printf("live-soak reconnect: disp=%llu marked=%d inp_init=%d\n",
               (unsigned long long)s2.disp_msgs, m2, i2);
        p3_live_sess_close(&s2);
        if (reconn_ok == 0 && (!m2 || !i2)) reconn_ok = 1;
    }

    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw, .size = sizeof(pw) });
    if (soak_ok != 0 || reconn_ok != 0) return 1;
    P3_ASSERT(disp_marked_snap);
    P3_ASSERT(inp_init_snap);
    return 0;
}
