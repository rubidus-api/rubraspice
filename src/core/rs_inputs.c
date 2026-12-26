/* SPDX-License-Identifier: MIT */
#include "rs_inputs.h"

#include "rs_spice_proto.h"
#include "rs_wire.h"

#include <string.h>

static uint32_t rs_button_to_mask(uint8_t button) {
    switch (button) {
    case RS_SPICE_MOUSE_BUTTON_LEFT:   return RS_SPICE_MOUSE_BUTTON_MASK_LEFT;
    case RS_SPICE_MOUSE_BUTTON_MIDDLE: return RS_SPICE_MOUSE_BUTTON_MASK_MIDDLE;
    case RS_SPICE_MOUSE_BUTTON_RIGHT:  return RS_SPICE_MOUSE_BUTTON_MASK_RIGHT;
    case RS_SPICE_MOUSE_BUTTON_UP:     return RS_SPICE_MOUSE_BUTTON_MASK_UP;
    case RS_SPICE_MOUSE_BUTTON_DOWN:   return RS_SPICE_MOUSE_BUTTON_MASK_DOWN;
    case RS_SPICE_MOUSE_BUTTON_SIDE:   return RS_SPICE_MOUSE_BUTTON_MASK_SIDE;
    case RS_SPICE_MOUSE_BUTTON_EXTRA:  return RS_SPICE_MOUSE_BUTTON_MASK_EXTRA;
    default:                           return 0u;
    }
}

bool rs_inputs_should_clip_cursor(
    bool captured,
    uint32_t mouse_mode,
    bool window_active,
    bool minimized) {
    return captured && window_active && !minimized &&
           mouse_mode == RS_SPICE_MOUSE_MODE_SERVER;
}

bool rs_inputs_should_request_client_mouse(
    uint32_t supported_modes,
    uint32_t current_mode,
    bool *inout_req_sent) {
    if (inout_req_sent == nullptr) return false;
    if (current_mode == RS_SPICE_MOUSE_MODE_CLIENT ||
        (supported_modes & RS_SPICE_MOUSE_MODE_CLIENT) == 0u) {
        *inout_req_sent = false;
        return false;
    }
    if (*inout_req_sent) return false;
    *inout_req_sent = true;
    return true;
}

proven_err_t rs_inputs_parse_mouse_mode(proven_mem_view_t body, uint32_t *out_supported, uint32_t *out_current) {
    if (out_supported == nullptr || out_current == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (body.ptr == nullptr || body.size < 4u) return PROVEN_ERR_INVALID_FORMAT;
    *out_supported = rs_get_u16_le(body.ptr);
    *out_current = rs_get_u16_le(body.ptr + 2u);
    return PROVEN_OK;
}

void rs_inputs_encode_mouse_mode_request(uint32_t mode, uint8_t out2[2]) {
    rs_put_u16_le(out2, (uint16_t)mode);
}

bool rs_inputs_merge_motion(int32_t *dx, int32_t *dy, int32_t add_dx, int32_t add_dy) {
    if (dx == nullptr || dy == nullptr) return false;
    int64_t x = (int64_t)*dx + add_dx;
    int64_t y = (int64_t)*dy + add_dy;
    if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) return false;
    *dx = (int32_t)x;
    *dy = (int32_t)y;
    return true;
}

void rs_inputs_state_init(rs_inputs_state_t *st) {
    if (st == nullptr) return;
    memset(st, 0, sizeof(*st));
}

proven_err_t rs_inputs_handle_msg(
    rs_inputs_state_t *st,
    uint16_t msg_type,
    proven_mem_view_t body) {
    if (st == nullptr) return PROVEN_ERR_INVALID_ARG;
    switch (msg_type) {
    case RS_SPICE_MSG_INPUTS_INIT:
        if (body.ptr == nullptr || body.size < 2u) return PROVEN_ERR_INVALID_FORMAT;
        st->server_modifiers = (body.size >= 4u)
            ? rs_get_u32_le(body.ptr)
            : (uint32_t)rs_get_u16_le(body.ptr);
        st->initialized = true;
        return PROVEN_OK;
    case RS_SPICE_MSG_INPUTS_KEY_MODIFIERS:
        if (body.ptr == nullptr || body.size < 2u) return PROVEN_ERR_INVALID_FORMAT;
        st->server_modifiers = (body.size >= 4u)
            ? rs_get_u32_le(body.ptr)
            : (uint32_t)rs_get_u16_le(body.ptr);
        return PROVEN_OK;
    case RS_SPICE_MSG_INPUTS_MOUSE_MOTION_ACK:
        st->motions_in_flight = (st->motions_in_flight >= 4u)
            ? (st->motions_in_flight - 4u)
            : 0u;
        return PROVEN_OK;
    default:
        return PROVEN_OK;
    }
}

bool rs_xt_is_make_only(uint32_t make_scancode) {
    return make_scancode == 0xf2u || make_scancode == 0xf1u;
}

uint32_t rs_xt_make_to_break(uint32_t make_scancode) {
    if (make_scancode == 0u) return 0u;
    if ((make_scancode & 0xffu) == 0xe0u) {
        return make_scancode | 0x8000u;
    }
    if ((make_scancode & 0xffu) == 0xe1u) {
        return make_scancode | 0x808000u;
    }
    return (make_scancode & 0xffu) | 0x80u;
}

uint32_t rs_win_lparam_to_xt_scancode(uint32_t vk, uint32_t lparam) {
    return rs_win_llhook_to_xt_scancode(
        vk, (lparam >> 16) & 0xffu, (lparam & (1u << 24)) != 0u);
}

uint32_t rs_win_llhook_to_xt_scancode(uint32_t vk, uint32_t scan_code, bool is_extended) {
    /* VK_HANGUL / VK_HANJA go out as right Alt (E0 38) and right Ctrl (E0 1D), the scancodes a
     * Korean Windows keyboard layout turns into these keys (in the guest too), each with a normal
     * break code. The bare set 1 bytes F2/F1 are no use here: a SPICE server reads the top bit of a
     * key byte as "released", so F2 arrives as the release of 0x72 and the press is never seen. */
    if (vk == 0x15u) return 0x38e0u; /* VK_HANGUL / VK_KANA */
    if (vk == 0x19u) return 0x1de0u; /* VK_HANJA / VK_KANJI */
    if (vk == 0x90u) return 0x45u; /* VK_NUMLOCK (non-extended XT 0x45) */
    if (vk == 0xa1u) return 0x36u; /* VK_RSHIFT (non-extended XT 0x36) */
    if (vk == 0x5bu) return 0x5be0u; /* VK_LWIN */
    if (vk == 0x5cu) return 0x5ce0u; /* VK_RWIN */
    if (vk == 0x5du) return 0x5de0u; /* VK_APPS */
    if (vk == 0x2cu) return 0x37e0u; /* VK_SNAPSHOT (PrintScreen) */
    if (vk == 0x13u) return 0x451de1u; /* VK_PAUSE (E1 1D 45) */

    uint32_t sc = scan_code & 0xffu;
    if (sc == 0u) return 0u;
    return is_extended ? (0xe0u | (sc << 8)) : sc;
}

void rs_inputs_encode_key_down(uint32_t make_scancode, uint8_t out4[4]) {
    rs_put_u32_le(out4, make_scancode);
}

void rs_inputs_encode_key_up(uint32_t make_scancode, uint8_t out4[4]) {
    rs_put_u32_le(out4, rs_xt_make_to_break(make_scancode));
}

void rs_inputs_encode_key_modifiers(uint32_t modifiers, uint8_t out2[2]) {
    rs_put_u16_le(out2, (uint16_t)(modifiers & 0xffffu));
}

void rs_inputs_encode_mouse_motion(int32_t dx, int32_t dy, uint32_t buttons, uint8_t out10[10]) {
    rs_put_i32_le(out10 + 0, dx);
    rs_put_i32_le(out10 + 4, dy);
    rs_put_u16_le(out10 + 8, (uint16_t)(buttons & 0xffffu));
}

void rs_inputs_encode_mouse_position(
    uint32_t x,
    uint32_t y,
    uint32_t buttons,
    uint8_t display_id,
    uint8_t out11[11]) {
    rs_put_u32_le(out11 + 0, x);
    rs_put_u32_le(out11 + 4, y);
    rs_put_u16_le(out11 + 8, (uint16_t)(buttons & 0xffffu));
    out11[10] = display_id;
}

void rs_inputs_encode_mouse_button(uint8_t button, uint32_t buttons, uint8_t out3[3]) {
    out3[0] = button;
    rs_put_u16_le(out3 + 1, (uint16_t)(buttons & 0xffffu));
}

proven_err_t rs_inputs_send_key_down(
    rs_spice_channel_t *ch,
    uint32_t make_scancode,
    proven_net_deadline_t until) {
    if (ch == nullptr || make_scancode == 0u) return PROVEN_ERR_INVALID_ARG;
    uint8_t buf[4];
    rs_inputs_encode_key_down(make_scancode, buf);
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_INPUTS_KEY_DOWN,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) }, until);
}

proven_err_t rs_inputs_send_key_up(
    rs_spice_channel_t *ch,
    uint32_t make_scancode,
    proven_net_deadline_t until) {
    if (ch == nullptr || make_scancode == 0u) return PROVEN_ERR_INVALID_ARG;
    if (rs_xt_is_make_only(make_scancode)) return PROVEN_OK;
    uint8_t buf[4];
    rs_inputs_encode_key_up(make_scancode, buf);
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_INPUTS_KEY_UP,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) }, until);
}

proven_err_t rs_inputs_send_key_modifiers(
    rs_spice_channel_t *ch,
    uint32_t modifiers,
    proven_net_deadline_t until) {
    if (ch == nullptr) return PROVEN_ERR_INVALID_ARG;
    uint8_t buf[2];
    rs_inputs_encode_key_modifiers(modifiers, buf);
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_INPUTS_KEY_MODIFIERS,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) }, until);
}

proven_err_t rs_inputs_send_mouse_motion(
    rs_spice_channel_t *ch,
    int32_t dx,
    int32_t dy,
    uint32_t buttons,
    proven_net_deadline_t until) {
    if (ch == nullptr) return PROVEN_ERR_INVALID_ARG;
    uint8_t buf[10];
    rs_inputs_encode_mouse_motion(dx, dy, buttons, buf);
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_INPUTS_MOUSE_MOTION,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) }, until);
}

proven_err_t rs_inputs_send_mouse_position(
    rs_spice_channel_t *ch,
    uint32_t x,
    uint32_t y,
    uint32_t buttons,
    uint8_t display_id,
    proven_net_deadline_t until) {
    if (ch == nullptr) return PROVEN_ERR_INVALID_ARG;
    uint8_t buf[11];
    rs_inputs_encode_mouse_position(x, y, buttons, display_id, buf);
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_INPUTS_MOUSE_POSITION,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) }, until);
}

proven_err_t rs_inputs_send_mouse_press(
    rs_spice_channel_t *ch,
    uint8_t button,
    uint32_t buttons,
    proven_net_deadline_t until) {
    if (ch == nullptr || button == RS_SPICE_MOUSE_BUTTON_INVALID) return PROVEN_ERR_INVALID_ARG;
    uint8_t buf[3];
    rs_inputs_encode_mouse_button(button, buttons, buf);
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_INPUTS_MOUSE_PRESS,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) }, until);
}

proven_err_t rs_inputs_send_mouse_release(
    rs_spice_channel_t *ch,
    uint8_t button,
    uint32_t buttons,
    proven_net_deadline_t until) {
    if (ch == nullptr || button == RS_SPICE_MOUSE_BUTTON_INVALID) return PROVEN_ERR_INVALID_ARG;
    uint8_t buf[3];
    rs_inputs_encode_mouse_button(button, buttons, buf);
    return rs_spice_channel_write_msg(
        ch, RS_SPICE_MSGC_INPUTS_MOUSE_RELEASE,
        (proven_mem_view_t){ .ptr = buf, .size = sizeof(buf) }, until);
}

proven_err_t rs_inputs_send_ctrl_alt_del(
    rs_spice_channel_t *ch,
    proven_net_deadline_t until) {
    if (ch == nullptr) return PROVEN_ERR_INVALID_ARG;
    const uint32_t seq[3] = { 0x1du, 0x38u, 0x53e0u };
    for (size_t i = 0; i < 3u; ++i) {
        proven_err_t err = rs_inputs_send_key_down(ch, seq[i], until);
        if (!proven_is_ok(err)) return err;
    }
    for (size_t i = 3u; i > 0u; --i) {
        proven_err_t err = rs_inputs_send_key_up(ch, seq[i - 1u], until);
        if (!proven_is_ok(err)) return err;
    }
    return PROVEN_OK;
}

int rs_wheel_steps(int *rest, int delta) {
    enum { NOTCH = 120, MAX_STEPS = 16 };
    if (rest == nullptr || delta == 0) return 0;
    if ((delta > 0) != (*rest > 0)) *rest = 0;      /* turned back: the part of a notch is void */
    int64_t sum = (int64_t)*rest + delta;
    int64_t steps = sum / NOTCH;
    *rest = (int)(sum % NOTCH);
    if (steps > MAX_STEPS) steps = MAX_STEPS;
    if (steps < -MAX_STEPS) steps = -MAX_STEPS;
    return (int)steps;
}

void rs_input_tracker_init(rs_input_tracker_t *t) {
    if (t == nullptr) return;
    memset(t, 0, sizeof(*t));
}

void rs_input_tracker_on_key(rs_input_tracker_t *t, uint32_t make_scancode, bool down) {
    if (t == nullptr || make_scancode == 0u || rs_xt_is_make_only(make_scancode)) return;
    if (make_scancode == 0x451de1u) {
        t->pause_down = down;
        return;
    }
    bool is_ext = (make_scancode & 0xffu) == 0xe0u;
    uint32_t code = is_ext ? ((make_scancode >> 8) & 0xffu) : (make_scancode & 0xffu);
    if (!is_ext && make_scancode > 0xffu) return;
    if (is_ext && (make_scancode > 0xffffu || code == 0u)) return;

    uint64_t *arr = is_ext ? t->ext_bits : t->normal_bits;
    uint64_t mask = (uint64_t)1u << (code & 63u);
    if (down) {
        arr[code >> 6] |= mask;
    } else {
        arr[code >> 6] &= ~mask;
    }
}

void rs_input_tracker_on_mouse_button(rs_input_tracker_t *t, uint8_t button, bool down) {
    if (t == nullptr) return;
    uint32_t mask = rs_button_to_mask(button);
    if (mask == 0u) return;
    if (down) {
        t->mouse_buttons_mask |= mask;
    } else {
        t->mouse_buttons_mask &= ~mask;
    }
}

size_t rs_input_tracker_drain(
    rs_input_tracker_t *t,
    uint32_t *out_scancodes,
    size_t max_scancodes,
    uint32_t *out_buttons_mask) {
    if (t == nullptr) return 0u;
    if (out_buttons_mask != nullptr) {
        *out_buttons_mask = t->mouse_buttons_mask;
        t->mouse_buttons_mask = 0u;
    } else if (out_scancodes == nullptr) {
        t->mouse_buttons_mask = 0u;
    }

    bool can_store = (out_scancodes != nullptr);
    size_t count = 0u;
    for (uint32_t word = 0u; word < 4u; ++word) {
        uint64_t nb = t->normal_bits[word];
        for (uint32_t bit = 0u; nb != 0u && bit < 64u; ++bit) {
            uint64_t bm = (uint64_t)1u << bit;
            if ((nb & bm) != 0u) {
                if (can_store && count >= max_scancodes) {
                    return count;
                }
                uint32_t sc = (word << 6) | bit;
                if (can_store) {
                    out_scancodes[count] = sc;
                }
                t->normal_bits[word] &= ~bm;
                ++count;
            }
        }
        uint64_t eb = t->ext_bits[word];
        for (uint32_t bit = 0u; eb != 0u && bit < 64u; ++bit) {
            uint64_t bm = (uint64_t)1u << bit;
            if ((eb & bm) != 0u) {
                if (can_store && count >= max_scancodes) {
                    return count;
                }
                uint32_t sc = 0xe0u | (((word << 6) | bit) << 8);
                if (can_store) {
                    out_scancodes[count] = sc;
                }
                t->ext_bits[word] &= ~bm;
                ++count;
            }
        }
    }
    if (t->pause_down) {
        if (!can_store || count < max_scancodes) {
            if (can_store) {
                out_scancodes[count] = 0x451de1u;
            }
            t->pause_down = false;
            ++count;
        }
    }
    return count;
}

/* Releases the keys of one word of the down-bits (`ext`: the 0xe0 ones). */
static proven_err_t rs_release_keys(
    rs_spice_channel_t *ch, uint64_t *bits, uint32_t word, bool ext, proven_net_deadline_t until) {
    for (uint32_t bit = 0u; *bits != 0u && bit < 64u; ++bit) {
        uint64_t bm = (uint64_t)1u << bit;
        if ((*bits & bm) == 0u) continue;
        uint32_t sc = (word << 6) | bit;
        proven_err_t err = rs_inputs_send_key_up(ch, ext ? 0xe0u | (sc << 8) : sc, until);
        if (!proven_is_ok(err)) return err;
        *bits &= ~bm;
    }
    return PROVEN_OK;
}

proven_err_t rs_input_tracker_release_all(
    rs_input_tracker_t *t,
    rs_spice_channel_t *ch,
    proven_net_deadline_t until) {
    if (t == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (ch == nullptr) {
        rs_input_tracker_init(t);
        return PROVEN_OK;
    }

    /* The first failed write ends it: a message cut short leaves the channel out of step, and
     * what is still down stays marked. */
    static const struct { uint32_t mask; uint8_t btn; } k_btns[] = {
        { RS_SPICE_MOUSE_BUTTON_MASK_LEFT,   RS_SPICE_MOUSE_BUTTON_LEFT },
        { RS_SPICE_MOUSE_BUTTON_MASK_MIDDLE, RS_SPICE_MOUSE_BUTTON_MIDDLE },
        { RS_SPICE_MOUSE_BUTTON_MASK_RIGHT,  RS_SPICE_MOUSE_BUTTON_RIGHT },
        { RS_SPICE_MOUSE_BUTTON_MASK_UP,     RS_SPICE_MOUSE_BUTTON_UP },
        { RS_SPICE_MOUSE_BUTTON_MASK_DOWN,   RS_SPICE_MOUSE_BUTTON_DOWN },
        { RS_SPICE_MOUSE_BUTTON_MASK_SIDE,   RS_SPICE_MOUSE_BUTTON_SIDE },
        { RS_SPICE_MOUSE_BUTTON_MASK_EXTRA,  RS_SPICE_MOUSE_BUTTON_EXTRA },
    };
    for (size_t i = 0; i < sizeof(k_btns) / sizeof(k_btns[0]); ++i) {
        if ((t->mouse_buttons_mask & k_btns[i].mask) == 0u) continue;
        uint32_t next_mask = t->mouse_buttons_mask & ~k_btns[i].mask;
        proven_err_t err = rs_inputs_send_mouse_release(ch, k_btns[i].btn, next_mask, until);
        if (!proven_is_ok(err)) return err;
        t->mouse_buttons_mask = next_mask;
    }
    for (uint32_t word = 0u; word < 4u; ++word) {
        proven_err_t err = rs_release_keys(ch, &t->normal_bits[word], word, false, until);
        if (proven_is_ok(err)) err = rs_release_keys(ch, &t->ext_bits[word], word, true, until);
        if (!proven_is_ok(err)) return err;
    }
    if (t->pause_down) {
        proven_err_t err = rs_inputs_send_key_up(ch, 0x451de1u, until);
        if (!proven_is_ok(err)) return err;
        t->pause_down = false;
    }
    return PROVEN_OK;
}

static int32_t rs_clamp_i64_i32(int64_t v) {
    if (v < (int64_t)INT32_MIN) return INT32_MIN;
    if (v > (int64_t)INT32_MAX) return INT32_MAX;
    return (int32_t)v;
}

rs_rect_i32_t rs_compute_fit_rect(
    int32_t client_w,
    int32_t client_h,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t top_inset) {
    rs_rect_i32_t empty = { 0, 0, 0, 0 };
    int64_t top_i = (top_inset < 0) ? 0 : (int64_t)top_inset;
    int64_t avail_w = (int64_t)client_w;
    int64_t avail_h = (int64_t)client_h - top_i;
    if (avail_w <= 0 || avail_h <= 0 || guest_w == 0u || guest_h == 0u) {
        return empty;
    }

    int64_t lhs = avail_w * (int64_t)guest_h;
    int64_t rhs = avail_h * (int64_t)guest_w;
    int64_t dst_w = 0;
    int64_t dst_h = 0;
    if (lhs <= rhs) {
        dst_w = avail_w;
        dst_h = (avail_w * (int64_t)guest_h) / (int64_t)guest_w;
    } else {
        dst_h = avail_h;
        dst_w = (avail_h * (int64_t)guest_w) / (int64_t)guest_h;
    }
    if (dst_w <= 0) dst_w = 1;
    if (dst_h <= 0) dst_h = 1;

    int64_t left = (avail_w - dst_w) / 2;
    int64_t top = top_i + (avail_h - dst_h) / 2;
    return (rs_rect_i32_t){
        .left = rs_clamp_i64_i32(left),
        .top = rs_clamp_i64_i32(top),
        .right = rs_clamp_i64_i32(left + dst_w),
        .bottom = rs_clamp_i64_i32(top + dst_h),
    };
}

bool rs_map_client_to_guest(
    int32_t cx,
    int32_t cy,
    rs_rect_i32_t fit,
    uint32_t guest_w,
    uint32_t guest_h,
    uint32_t *out_gx,
    uint32_t *out_gy) {
    if (out_gx == nullptr || out_gy == nullptr || guest_w == 0u || guest_h == 0u) {
        return false;
    }
    int64_t fit_w = (int64_t)fit.right - (int64_t)fit.left;
    int64_t fit_h = (int64_t)fit.bottom - (int64_t)fit.top;
    if (fit_w <= 0 || fit_h <= 0) return false;
    if (cx < fit.left || cx >= fit.right || cy < fit.top || cy >= fit.bottom) {
        return false;
    }
    int64_t dx = (int64_t)cx - (int64_t)fit.left;
    int64_t dy = (int64_t)cy - (int64_t)fit.top;
    int64_t gx = (int64_t)(((uint64_t)dx * (uint64_t)guest_w) / (uint64_t)fit_w);
    int64_t gy = (int64_t)(((uint64_t)dy * (uint64_t)guest_h) / (uint64_t)fit_h);
    if (gx >= (int64_t)guest_w) gx = (int64_t)guest_w - 1;
    if (gy >= (int64_t)guest_h) gy = (int64_t)guest_h - 1;
    *out_gx = (uint32_t)gx;
    *out_gy = (uint32_t)gy;
    return true;
}

void rs_compute_guest_target_resolution(
    rs_hidpi_sync_t sync_mode,
    int32_t client_w,
    int32_t client_h,
    uint32_t host_dpi,
    uint32_t *out_w,
    uint32_t *out_h) {
    if (out_w == nullptr || out_h == nullptr) return;
    if (client_w <= 0 || client_h <= 0) {
        *out_w = 0u;
        *out_h = 0u;
        return;
    }
    uint32_t dpi = (host_dpi < 96u) ? 96u : host_dpi;
    uint32_t tw = (uint32_t)client_w;
    uint32_t th = (uint32_t)client_h;
    if (sync_mode == RS_HIDPI_SYNC_LOGICAL && dpi > 96u) {
        tw = (uint32_t)(((uint64_t)(uint32_t)client_w * 96u + (dpi / 2u)) / dpi);
        th = (uint32_t)(((uint64_t)(uint32_t)client_h * 96u + (dpi / 2u)) / dpi);
    }
    if (tw < RS_FORCED_W_MIN) tw = RS_FORCED_W_MIN;
    if (tw > RS_FORCED_W_MAX) tw = RS_FORCED_W_MAX;
    if (th < RS_FORCED_H_MIN) th = RS_FORCED_H_MIN;
    if (th > RS_FORCED_H_MAX) th = RS_FORCED_H_MAX;
    *out_w = tw;
    *out_h = th;
}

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
    uint32_t host_dpi) {
    rs_viewport_layout_t vp = { 0 };
    int64_t top_i = (top_inset < 0) ? 0 : (int64_t)top_inset;
    int64_t avail_w = (int64_t)client_w;
    int64_t avail_h = (int64_t)client_h - top_i;
    if (avail_w <= 0 || avail_h <= 0 || guest_w == 0u || guest_h == 0u) {
        return vp;
    }

    uint32_t dpi = (host_dpi < 96u) ? 96u : host_dpi;
    int64_t gw = (guest_w > (uint32_t)INT32_MAX) ? (int64_t)INT32_MAX : (int64_t)guest_w;
    int64_t gh = (guest_h > (uint32_t)INT32_MAX) ? (int64_t)INT32_MAX : (int64_t)guest_h;

    switch (mode) {
    case RS_SCALE_ONE_TO_ONE:
        if (sync_mode == RS_HIDPI_SYNC_LOGICAL && dpi > 96u) {
            int64_t phys_w = (gw * (int64_t)dpi + 48) / 96;
            int64_t phys_h = (gh * (int64_t)dpi + 48) / 96;
            if (phys_w < 1) phys_w = 1;
            if (phys_h < 1) phys_h = 1;

            if (phys_w <= avail_w) {
                int64_t l = (avail_w - phys_w) / 2;
                vp.dst_rect.left = rs_clamp_i64_i32(l);
                vp.dst_rect.right = rs_clamp_i64_i32(l + phys_w);
                vp.src_rect.left = 0;
                vp.src_rect.right = (int32_t)gw;
                vp.scroll_max_x = 0;
            } else {
                int64_t vis_gw = (avail_w * 96 + (int64_t)dpi / 2) / (int64_t)dpi;
                if (vis_gw < 1) vis_gw = 1;
                if (vis_gw > gw) vis_gw = gw;
                int64_t smax = gw - vis_gw;
                vp.scroll_max_x = rs_clamp_i64_i32(smax);
                int64_t sx = (int64_t)scroll_x;
                if (sx < 0) sx = 0;
                if (sx > smax) sx = smax;
                vp.dst_rect.left = 0;
                vp.dst_rect.right = rs_clamp_i64_i32(avail_w);
                vp.src_rect.left = rs_clamp_i64_i32(sx);
                vp.src_rect.right = rs_clamp_i64_i32(sx + vis_gw);
            }
            if (phys_h <= avail_h) {
                int64_t t = top_i + (avail_h - phys_h) / 2;
                vp.dst_rect.top = rs_clamp_i64_i32(t);
                vp.dst_rect.bottom = rs_clamp_i64_i32(t + phys_h);
                vp.src_rect.top = 0;
                vp.src_rect.bottom = (int32_t)gh;
                vp.scroll_max_y = 0;
            } else {
                int64_t vis_gh = (avail_h * 96 + (int64_t)dpi / 2) / (int64_t)dpi;
                if (vis_gh < 1) vis_gh = 1;
                if (vis_gh > gh) vis_gh = gh;
                int64_t smax = gh - vis_gh;
                vp.scroll_max_y = rs_clamp_i64_i32(smax);
                int64_t sy = (int64_t)scroll_y;
                if (sy < 0) sy = 0;
                if (sy > smax) sy = smax;
                vp.dst_rect.top = rs_clamp_i64_i32(top_i);
                vp.dst_rect.bottom = rs_clamp_i64_i32(top_i + avail_h);
                vp.src_rect.top = rs_clamp_i64_i32(sy);
                vp.src_rect.bottom = rs_clamp_i64_i32(sy + vis_gh);
            }
            vp.integer_scale = ((dpi % 96u) == 0u) ? (int32_t)(dpi / 96u) : 1;
            vp.crisp_nearest = ((dpi % 96u) == 0u);
            return vp;
        }
        if (gw <= avail_w) {
            int64_t l = (avail_w - gw) / 2;
            vp.dst_rect.left = rs_clamp_i64_i32(l);
            vp.dst_rect.right = rs_clamp_i64_i32(l + gw);
            vp.src_rect.left = 0;
            vp.src_rect.right = (int32_t)gw;
            vp.scroll_max_x = 0;
        } else {
            int64_t smax = gw - avail_w;
            vp.scroll_max_x = rs_clamp_i64_i32(smax);
            int64_t sx = (int64_t)scroll_x;
            if (sx < 0) sx = 0;
            if (sx > smax) sx = smax;
            vp.dst_rect.left = 0;
            vp.dst_rect.right = (int32_t)avail_w;
            vp.src_rect.left = rs_clamp_i64_i32(sx);
            vp.src_rect.right = rs_clamp_i64_i32(sx + avail_w);
        }
        if (gh <= avail_h) {
            int64_t t = top_i + (avail_h - gh) / 2;
            vp.dst_rect.top = rs_clamp_i64_i32(t);
            vp.dst_rect.bottom = rs_clamp_i64_i32(t + gh);
            vp.src_rect.top = 0;
            vp.src_rect.bottom = (int32_t)gh;
            vp.scroll_max_y = 0;
        } else {
            int64_t smax = gh - avail_h;
            vp.scroll_max_y = rs_clamp_i64_i32(smax);
            int64_t sy = (int64_t)scroll_y;
            if (sy < 0) sy = 0;
            if (sy > smax) sy = smax;
            vp.dst_rect.top = rs_clamp_i64_i32(top_i);
            vp.dst_rect.bottom = rs_clamp_i64_i32(top_i + avail_h);
            vp.src_rect.top = rs_clamp_i64_i32(sy);
            vp.src_rect.bottom = rs_clamp_i64_i32(sy + avail_h);
        }
        vp.integer_scale = 1;
        vp.crisp_nearest = false;
        return vp;

    case RS_SCALE_STRETCH:
        vp.dst_rect = (rs_rect_i32_t){ 0, rs_clamp_i64_i32(top_i), (int32_t)avail_w, rs_clamp_i64_i32(top_i + avail_h) };
        vp.src_rect = (rs_rect_i32_t){ 0, 0, (int32_t)gw, (int32_t)gh };
        return vp;

    case RS_SCALE_INTEGER: {
        int64_t sx = avail_w / gw;
        int64_t sy = avail_h / gh;
        int64_t s = (sx < sy) ? sx : sy;
        if (s >= 1) {
            int64_t dw = gw * s;
            int64_t dh = gh * s;
            int64_t l = (avail_w - dw) / 2;
            int64_t t = top_i + (avail_h - dh) / 2;
            vp.dst_rect = (rs_rect_i32_t){
                rs_clamp_i64_i32(l), rs_clamp_i64_i32(t),
                rs_clamp_i64_i32(l + dw), rs_clamp_i64_i32(t + dh)
            };
            vp.src_rect = (rs_rect_i32_t){ 0, 0, (int32_t)gw, (int32_t)gh };
            vp.integer_scale = rs_clamp_i64_i32(s);
            vp.crisp_nearest = (s >= 2);
            return vp;
        }
        vp.dst_rect = rs_compute_fit_rect(client_w, client_h, guest_w, guest_h, top_inset);
        vp.src_rect = (rs_rect_i32_t){ 0, 0, (int32_t)gw, (int32_t)gh };
        return vp;
    }

    case RS_SCALE_FIT:
    case RS_SCALE_AUTO_RESIZE:
    default:
        vp.dst_rect = rs_compute_fit_rect(client_w, client_h, guest_w, guest_h, top_inset);
        vp.src_rect = (rs_rect_i32_t){ 0, 0, (int32_t)gw, (int32_t)gh };
        return vp;
    }
}

rs_viewport_layout_t rs_compute_viewport_layout(
    rs_scale_mode_t mode,
    int32_t client_w,
    int32_t client_h,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t top_inset,
    int32_t scroll_x,
    int32_t scroll_y) {
    return rs_compute_viewport_layout_dpi(
        mode, RS_HIDPI_SYNC_GUEST_NATIVE,
        client_w, client_h, guest_w, guest_h,
        top_inset, scroll_x, scroll_y, 96u);
}

bool rs_map_client_to_guest_viewport(
    int32_t cx,
    int32_t cy,
    const rs_viewport_layout_t *vp,
    uint32_t guest_w,
    uint32_t guest_h,
    uint32_t *out_gx,
    uint32_t *out_gy) {
    if (vp == nullptr || out_gx == nullptr || out_gy == nullptr ||
        guest_w == 0u || guest_h == 0u) {
        return false;
    }
    int64_t dst_w = (int64_t)vp->dst_rect.right - (int64_t)vp->dst_rect.left;
    int64_t dst_h = (int64_t)vp->dst_rect.bottom - (int64_t)vp->dst_rect.top;
    int64_t src_w = (int64_t)vp->src_rect.right - (int64_t)vp->src_rect.left;
    int64_t src_h = (int64_t)vp->src_rect.bottom - (int64_t)vp->src_rect.top;
    if (dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0) {
        return false;
    }
    if (cx < vp->dst_rect.left || cx >= vp->dst_rect.right ||
        cy < vp->dst_rect.top || cy >= vp->dst_rect.bottom) {
        return false;
    }
    int64_t dx = (int64_t)cx - (int64_t)vp->dst_rect.left;
    int64_t dy = (int64_t)cy - (int64_t)vp->dst_rect.top;
    int64_t gx = (int64_t)vp->src_rect.left + (int64_t)(((uint64_t)dx * (uint64_t)src_w) / (uint64_t)dst_w);
    int64_t gy = (int64_t)vp->src_rect.top + (int64_t)(((uint64_t)dy * (uint64_t)src_h) / (uint64_t)dst_h);
    if (gx < 0) gx = 0;
    if (gy < 0) gy = 0;
    if (gx >= (int64_t)guest_w) gx = (int64_t)guest_w - 1;
    if (gy >= (int64_t)guest_h) gy = (int64_t)guest_h - 1;
    *out_gx = (uint32_t)gx;
    *out_gy = (uint32_t)gy;
    return true;
}

bool rs_compute_uv_rect(
    uint32_t surf_w,
    uint32_t surf_h,
    rs_rect_i32_t src_rect,
    rs_uv_rect_t *out_uv) {
    if (out_uv == nullptr || surf_w == 0u || surf_h == 0u) {
        return false;
    }
    int64_t l = (int64_t)src_rect.left;
    int64_t t = (int64_t)src_rect.top;
    int64_t r = (int64_t)src_rect.right;
    int64_t b = (int64_t)src_rect.bottom;
    if (r <= l || b <= t) {
        l = 0;
        t = 0;
        r = (int64_t)surf_w;
        b = (int64_t)surf_h;
    }
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (int64_t)surf_w) r = (int64_t)surf_w;
    if (b > (int64_t)surf_h) b = (int64_t)surf_h;
    if (r <= l || b <= t) {
        return false;
    }
    double fw = (double)surf_w;
    double fh = (double)surf_h;
    out_uv->u0 = (float)((double)l / fw);
    out_uv->v0 = (float)((double)t / fh);
    out_uv->u_span = (float)((double)(r - l) / fw);
    out_uv->v_span = (float)((double)(b - t) / fh);
    return true;
}

bool rs_fit_window_to_guest(
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t max_w,
    int32_t max_h,
    int32_t top_inset,
    int32_t *out_client_w,
    int32_t *out_client_h) {
    if (out_client_w == nullptr || out_client_h == nullptr) return false;
    if (top_inset < 0) top_inset = 0;
    int64_t room_h = (int64_t)max_h - top_inset;
    if (guest_w == 0u || guest_h == 0u || max_w <= 0 || room_h <= 0) return false;
    int64_t gw = guest_w, gh = guest_h, w = gw, h = gh;
    if (gw > max_w || gh > room_h) {
        if (gw * room_h >= gh * (int64_t)max_w) {      /* the width limits */
            w = max_w;
            h = (gh * max_w * 2 + gw) / (gw * 2);
        } else {                                        /* the height limits */
            h = room_h;
            w = (gw * room_h * 2 + gh) / (gh * 2);
        }
        if (w < 1) w = 1;
        if (h < 1) h = 1;
    }
    *out_client_w = (int32_t)w;
    *out_client_h = (int32_t)(h + top_inset);
    return true;
}

bool rs_keep_aspect_sizing(
    int32_t rect[4],
    int edge,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t frame_w,
    int32_t frame_h,
    int32_t top_inset) {
    if (rect == nullptr || guest_w == 0u || guest_h == 0u || edge < 1 || edge > 8) return false;
    if (top_inset < 0) top_inset = 0;
    int64_t cw = (int64_t)rect[2] - rect[0] - frame_w;
    int64_t ch = (int64_t)rect[3] - rect[1] - frame_h - top_inset;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    const int64_t gw = guest_w, gh = guest_h;
    bool by_width;                              /* true: the width rules, the height follows */
    if (edge == 1 || edge == 2) {
        by_width = true;
    } else if (edge == 3 || edge == 6) {
        by_width = false;
    } else {
        /* corners: the side that is larger for the ratio rules, so the window grows */
        by_width = (cw * gh >= ch * gw);
    }
    if (by_width) {
        ch = (cw * gh * 2 + gw) / (gw * 2);
        if (ch < 1) ch = 1;
    } else {
        cw = (ch * gw * 2 + gh) / (gh * 2);
        if (cw < 1) cw = 1;
    }
    const int32_t ww = (int32_t)(cw + frame_w), wh = (int32_t)(ch + frame_h + top_inset);
    /* WMSZ: 1 LEFT 2 RIGHT 3 TOP 4 TOPLEFT 5 TOPRIGHT 6 BOTTOM 7 BOTTOMLEFT 8 BOTTOMRIGHT */
    const bool left = (edge == 1 || edge == 4 || edge == 7);
    const bool top = (edge == 3 || edge == 4 || edge == 5);
    if (left) rect[0] = rect[2] - ww; else rect[2] = rect[0] + ww;
    if (top) rect[1] = rect[3] - wh; else rect[3] = rect[1] + wh;
    return true;
}
