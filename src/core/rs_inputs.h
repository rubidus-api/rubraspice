/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_INPUTS_H
#define RUBRASPICE_INPUTS_H

#include "rs_settings.h"
#include "rs_spice_conn.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_SPICE_MOD_SCROLL_LOCK = (1u << 0),
    RS_SPICE_MOD_NUM_LOCK = (1u << 1),
    RS_SPICE_MOD_CAPS_LOCK = (1u << 2),
};

enum {
    RS_SPICE_MOUSE_BUTTON_INVALID = 0,
    RS_SPICE_MOUSE_BUTTON_LEFT = 1,
    RS_SPICE_MOUSE_BUTTON_MIDDLE = 2,
    RS_SPICE_MOUSE_BUTTON_RIGHT = 3,
    RS_SPICE_MOUSE_BUTTON_UP = 4,
    RS_SPICE_MOUSE_BUTTON_DOWN = 5,
    RS_SPICE_MOUSE_BUTTON_SIDE = 6,
    RS_SPICE_MOUSE_BUTTON_EXTRA = 7,
};

enum {
    RS_SPICE_MOUSE_BUTTON_MASK_LEFT = (1u << 0),
    RS_SPICE_MOUSE_BUTTON_MASK_MIDDLE = (1u << 1),
    RS_SPICE_MOUSE_BUTTON_MASK_RIGHT = (1u << 2),
    RS_SPICE_MOUSE_BUTTON_MASK_UP = (1u << 3),
    RS_SPICE_MOUSE_BUTTON_MASK_DOWN = (1u << 4),
    RS_SPICE_MOUSE_BUTTON_MASK_SIDE = (1u << 5),
    RS_SPICE_MOUSE_BUTTON_MASK_EXTRA = (1u << 6),
};

typedef struct {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} rs_rect_i32_t;

typedef struct {
    bool     initialized;
    uint32_t server_modifiers;
    uint32_t motions_in_flight;
} rs_inputs_state_t;

typedef struct {
    uint64_t normal_bits[4];
    uint64_t ext_bits[4];
    bool     pause_down;
    uint32_t mouse_buttons_mask;
} rs_input_tracker_t;

bool rs_inputs_should_clip_cursor(
    bool captured,
    uint32_t mouse_mode,
    bool window_active,
    bool minimized);
bool rs_inputs_should_request_client_mouse(
    uint32_t supported_modes,
    uint32_t current_mode,
    bool *inout_req_sent);

/* MAIN_MOUSE_MODE is two flags16 (4 bytes) and MOUSE_MODE_REQUEST one (2 bytes); only MAIN_INIT
 * carries the modes as uint32. */
proven_err_t rs_inputs_parse_mouse_mode(proven_mem_view_t body, uint32_t *out_supported, uint32_t *out_current);
void rs_inputs_encode_mouse_mode_request(uint32_t mode, uint8_t out2[2]);

/* Adds a relative move to one still waiting to be sent. False, and nothing changed, on overflow. */
bool rs_inputs_merge_motion(int32_t *dx, int32_t *dy, int32_t add_dx, int32_t add_dy);

void rs_inputs_state_init(rs_inputs_state_t *st);
proven_err_t rs_inputs_handle_msg(
    rs_inputs_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body);

bool rs_xt_is_make_only(uint32_t make_scancode);
uint32_t rs_xt_make_to_break(uint32_t make_scancode);
uint32_t rs_win_lparam_to_xt_scancode(uint32_t vk, uint32_t lparam);
uint32_t rs_win_llhook_to_xt_scancode(uint32_t vk, uint32_t scan_code, bool is_extended);

void rs_inputs_encode_key_down(uint32_t make_scancode, uint8_t out4[4]);
void rs_inputs_encode_key_up(uint32_t make_scancode, uint8_t out4[4]);
void rs_inputs_encode_key_modifiers(uint32_t modifiers, uint8_t out2[2]);
void rs_inputs_encode_mouse_motion(int32_t dx, int32_t dy, uint32_t buttons, uint8_t out10[10]);
void rs_inputs_encode_mouse_position(
    uint32_t x,
    uint32_t y,
    uint32_t buttons,
    uint8_t display_id,
    uint8_t out11[11]);
void rs_inputs_encode_mouse_button(uint8_t button, uint32_t buttons, uint8_t out3[3]);

proven_err_t rs_inputs_send_key_down(
    rs_spice_channel_t *ch,
    uint32_t make_scancode,
    proven_net_deadline_t until);
proven_err_t rs_inputs_send_key_up(
    rs_spice_channel_t *ch,
    uint32_t make_scancode,
    proven_net_deadline_t until);
proven_err_t rs_inputs_send_key_modifiers(
    rs_spice_channel_t *ch,
    uint32_t modifiers,
    proven_net_deadline_t until);
proven_err_t rs_inputs_send_mouse_motion(
    rs_spice_channel_t *ch,
    int32_t dx,
    int32_t dy,
    uint32_t buttons,
    proven_net_deadline_t until);
proven_err_t rs_inputs_send_mouse_position(
    rs_spice_channel_t *ch,
    uint32_t x,
    uint32_t y,
    uint32_t buttons,
    uint8_t display_id,
    proven_net_deadline_t until);
proven_err_t rs_inputs_send_mouse_press(
    rs_spice_channel_t *ch,
    uint8_t button,
    uint32_t buttons,
    proven_net_deadline_t until);
proven_err_t rs_inputs_send_mouse_release(
    rs_spice_channel_t *ch,
    uint8_t button,
    uint32_t buttons,
    proven_net_deadline_t until);
proven_err_t rs_inputs_send_ctrl_alt_del(
    rs_spice_channel_t *ch,
    proven_net_deadline_t until);

/* Wheel notches (up: positive) in a Windows wheel message of `delta`; 120 is one. A fine wheel or a
 * touchpad sends less at a time: `rest` keeps the part that is not a notch yet. At most 16. */
int rs_wheel_steps(int *rest, int delta);

void rs_input_tracker_init(rs_input_tracker_t *t);
void rs_input_tracker_on_key(rs_input_tracker_t *t, uint32_t make_scancode, bool down);
void rs_input_tracker_on_mouse_button(rs_input_tracker_t *t, uint8_t button, bool down);
size_t rs_input_tracker_drain(
    rs_input_tracker_t *t,
    uint32_t *out_scancodes,
    size_t max_scancodes,
    uint32_t *out_buttons_mask);
proven_err_t rs_input_tracker_release_all(
    rs_input_tracker_t *t,
    rs_spice_channel_t *ch,
    proven_net_deadline_t until);

typedef struct {
    rs_rect_i32_t dst_rect;
    rs_rect_i32_t src_rect;
    int32_t       scroll_max_x;
    int32_t       scroll_max_y;
    int32_t       integer_scale;
    bool          crisp_nearest;
} rs_viewport_layout_t;

rs_rect_i32_t rs_compute_fit_rect(
    int32_t client_w,
    int32_t client_h,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t top_inset);
bool rs_map_client_to_guest(
    int32_t cx,
    int32_t cy,
    rs_rect_i32_t fit,
    uint32_t guest_w,
    uint32_t guest_h,
    uint32_t *out_gx,
    uint32_t *out_gy);

void rs_compute_guest_target_resolution(
    rs_hidpi_sync_t sync_mode,
    int32_t client_w,
    int32_t client_h,
    uint32_t host_dpi,
    uint32_t *out_w,
    uint32_t *out_h);

rs_viewport_layout_t rs_compute_viewport_layout_dpi(
    rs_scale_mode_t mode,
    rs_hidpi_sync_t sync_mode,
    int32_t client_w,
    int32_t client_h,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t top_inset,
    int32_t scroll_x,
    int32_t scroll_y,
    uint32_t host_dpi);

/* The client size that shows a guest_w x guest_h screen below a top_inset toolbar: the guest at
 * one pixel per pixel when it fits in max_w x max_h, otherwise the largest size with the same
 * aspect ratio that does (each side rounded to the nearest pixel, at least 1). False when a
 * size is zero or the room below the inset is empty. */
bool rs_fit_window_to_guest(
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t max_w,
    int32_t max_h,
    int32_t top_inset,
    int32_t *out_client_w,
    int32_t *out_client_h);

/* Keep aspect ratio while the user drags a window edge (WM_SIZING). rect is the window
 * rectangle {left, top, right, bottom}; the frame adds frame_w x frame_h around the client,
 * whose top top_inset pixels are the toolbar. edge is the WMSZ_ value: 1 left, 2 right, 3 top,
 * 4 top-left, 5 top-right, 6 bottom, 7 bottom-left, 8 bottom-right. A side
 * edge sets the height, a top or bottom edge the width; a corner keeps whichever side is larger
 * for the ratio (the window grows).
 * The edge opposite the dragged one stays put. False (rect untouched) when a size is zero. */
bool rs_keep_aspect_sizing(
    int32_t rect[4],
    int edge,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t frame_w,
    int32_t frame_h,
    int32_t top_inset);

rs_viewport_layout_t rs_compute_viewport_layout(
    rs_scale_mode_t mode,
    int32_t client_w,
    int32_t client_h,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t top_inset,
    int32_t scroll_x,
    int32_t scroll_y);
bool rs_map_client_to_guest_viewport(
    int32_t cx,
    int32_t cy,
    const rs_viewport_layout_t *vp,
    uint32_t guest_w,
    uint32_t guest_h,
    uint32_t *out_gx,
    uint32_t *out_gy);

typedef struct {
    float u0;
    float v0;
    float u_span;
    float v_span;
} rs_uv_rect_t;

bool rs_compute_uv_rect(
    uint32_t surf_w,
    uint32_t surf_h,
    rs_rect_i32_t src_rect,
    rs_uv_rect_t *out_uv);

#endif /* RUBRASPICE_INPUTS_H */
