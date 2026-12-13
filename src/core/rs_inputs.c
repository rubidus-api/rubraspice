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
    default:                           return 0u;
    }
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
    if (vk == 0x15u) return 0xf2u; /* VK_HANGUL / VK_KANA */
    if (vk == 0x19u) return 0xf1u; /* VK_HANJA / VK_KANJI */
    if (vk == 0x90u) return 0x45u; /* VK_NUMLOCK (non-extended XT 0x45) */
    if (vk == 0xa1u) return 0x36u; /* VK_RSHIFT (non-extended XT 0x36) */
    if (vk == 0x5bu) return 0x5be0u; /* VK_LWIN */
    if (vk == 0x5cu) return 0x5ce0u; /* VK_RWIN */
    if (vk == 0x5du) return 0x5de0u; /* VK_APPS */
    if (vk == 0x2cu) return 0x37e0u; /* VK_SNAPSHOT (PrintScreen) */
    if (vk == 0x13u) return 0x1d45e1u; /* VK_PAUSE */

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

void rs_inputs_encode_key_modifiers(uint32_t modifiers, uint8_t out4[4]) {
    rs_put_u32_le(out4, modifiers);
}

void rs_inputs_encode_mouse_motion(int32_t dx, int32_t dy, uint32_t buttons, uint8_t out12[12]) {
    rs_put_i32_le(out12 + 0, dx);
    rs_put_i32_le(out12 + 4, dy);
    rs_put_u32_le(out12 + 8, buttons);
}

void rs_inputs_encode_mouse_position(
    uint32_t x,
    uint32_t y,
    uint32_t buttons,
    uint8_t display_id,
    uint8_t out13[13]) {
    rs_put_u32_le(out13 + 0, x);
    rs_put_u32_le(out13 + 4, y);
    rs_put_u32_le(out13 + 8, buttons);
    out13[12] = display_id;
}

void rs_inputs_encode_mouse_button(uint8_t button, uint32_t buttons, uint8_t out5[5]) {
    out5[0] = button;
    rs_put_u32_le(out5 + 1, buttons);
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
    uint8_t buf[4];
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
    uint8_t buf[12];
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
    uint8_t buf[13];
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
    uint8_t buf[5];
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
    uint8_t buf[5];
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

void rs_input_tracker_init(rs_input_tracker_t *t) {
    if (t == nullptr) return;
    memset(t, 0, sizeof(*t));
}

void rs_input_tracker_on_key(rs_input_tracker_t *t, uint32_t make_scancode, bool down) {
    if (t == nullptr || make_scancode == 0u) return;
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
    }
    t->mouse_buttons_mask = 0u;

    size_t count = 0u;
    for (uint32_t word = 0u; word < 4u; ++word) {
        uint64_t nb = t->normal_bits[word];
        t->normal_bits[word] = 0u;
        for (uint32_t bit = 0u; nb != 0u && bit < 64u; ++bit) {
            if ((nb & ((uint64_t)1u << bit)) != 0u) {
                uint32_t sc = (word << 6) | bit;
                if (out_scancodes != nullptr && count < max_scancodes) {
                    out_scancodes[count] = sc;
                }
                ++count;
            }
        }
        uint64_t eb = t->ext_bits[word];
        t->ext_bits[word] = 0u;
        for (uint32_t bit = 0u; eb != 0u && bit < 64u; ++bit) {
            if ((eb & ((uint64_t)1u << bit)) != 0u) {
                uint32_t sc = 0xe0u | (((word << 6) | bit) << 8);
                if (out_scancodes != nullptr && count < max_scancodes) {
                    out_scancodes[count] = sc;
                }
                ++count;
            }
        }
    }
    return count;
}

proven_err_t rs_input_tracker_release_all(
    rs_input_tracker_t *t,
    rs_spice_channel_t *ch,
    proven_net_deadline_t until) {
    if (t == nullptr) return PROVEN_ERR_INVALID_ARG;
    uint32_t scs[512];
    uint32_t btn_mask = 0u;
    size_t n = rs_input_tracker_drain(t, scs, 512u, &btn_mask);
    if (ch == nullptr) return PROVEN_OK;

    proven_err_t first_err = PROVEN_OK;
    static const struct { uint32_t mask; uint8_t btn; } k_btns[] = {
        { RS_SPICE_MOUSE_BUTTON_MASK_LEFT,   RS_SPICE_MOUSE_BUTTON_LEFT },
        { RS_SPICE_MOUSE_BUTTON_MASK_MIDDLE, RS_SPICE_MOUSE_BUTTON_MIDDLE },
        { RS_SPICE_MOUSE_BUTTON_MASK_RIGHT,  RS_SPICE_MOUSE_BUTTON_RIGHT },
        { RS_SPICE_MOUSE_BUTTON_MASK_UP,     RS_SPICE_MOUSE_BUTTON_UP },
        { RS_SPICE_MOUSE_BUTTON_MASK_DOWN,   RS_SPICE_MOUSE_BUTTON_DOWN },
    };
    uint32_t cur_mask = btn_mask;
    for (size_t i = 0; i < sizeof(k_btns) / sizeof(k_btns[0]); ++i) {
        if ((btn_mask & k_btns[i].mask) != 0u) {
            cur_mask &= ~k_btns[i].mask;
            proven_err_t err = rs_inputs_send_mouse_release(ch, k_btns[i].btn, cur_mask, until);
            if (!proven_is_ok(err) && proven_is_ok(first_err)) first_err = err;
        }
    }
    size_t send_n = n < 512u ? n : 512u;
    for (size_t i = 0; i < send_n; ++i) {
        proven_err_t err = rs_inputs_send_key_up(ch, scs[i], until);
        if (!proven_is_ok(err) && proven_is_ok(first_err)) first_err = err;
    }
    return first_err;
}

rs_rect_i32_t rs_compute_fit_rect(
    int32_t client_w,
    int32_t client_h,
    uint32_t guest_w,
    uint32_t guest_h,
    int32_t top_inset) {
    rs_rect_i32_t empty = { 0, 0, 0, 0 };
    if (top_inset < 0) top_inset = 0;
    int32_t avail_w = client_w;
    int32_t avail_h = client_h - top_inset;
    if (avail_w <= 0 || avail_h <= 0 || guest_w == 0u || guest_h == 0u) {
        return empty;
    }

    int64_t lhs = (int64_t)avail_w * (int64_t)guest_h;
    int64_t rhs = (int64_t)avail_h * (int64_t)guest_w;
    int32_t dst_w = 0;
    int32_t dst_h = 0;
    if (lhs <= rhs) {
        dst_w = avail_w;
        dst_h = (int32_t)(((int64_t)avail_w * (int64_t)guest_h) / (int64_t)guest_w);
    } else {
        dst_h = avail_h;
        dst_w = (int32_t)(((int64_t)avail_h * (int64_t)guest_w) / (int64_t)guest_h);
    }
    if (dst_w <= 0) dst_w = 1;
    if (dst_h <= 0) dst_h = 1;

    int32_t left = (avail_w - dst_w) / 2;
    int32_t top = top_inset + (avail_h - dst_h) / 2;
    return (rs_rect_i32_t){
        .left = left,
        .top = top,
        .right = left + dst_w,
        .bottom = top + dst_h,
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
    int32_t fit_w = fit.right - fit.left;
    int32_t fit_h = fit.bottom - fit.top;
    if (fit_w <= 0 || fit_h <= 0) return false;
    if (cx < fit.left || cx >= fit.right || cy < fit.top || cy >= fit.bottom) {
        return false;
    }
    int64_t gx = ((int64_t)(cx - fit.left) * (int64_t)guest_w) / (int64_t)fit_w;
    int64_t gy = ((int64_t)(cy - fit.top) * (int64_t)guest_h) / (int64_t)fit_h;
    if (gx >= (int64_t)guest_w) gx = (int64_t)guest_w - 1;
    if (gy >= (int64_t)guest_h) gy = (int64_t)guest_h - 1;
    *out_gx = (uint32_t)gx;
    *out_gy = (uint32_t)gy;
    return true;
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
    rs_viewport_layout_t vp = { 0 };
    if (top_inset < 0) top_inset = 0;
    int32_t avail_w = client_w;
    int32_t avail_h = client_h - top_inset;
    if (avail_w <= 0 || avail_h <= 0 || guest_w == 0u || guest_h == 0u) {
        return vp;
    }

    int32_t gw = (guest_w > (uint32_t)INT32_MAX) ? INT32_MAX : (int32_t)guest_w;
    int32_t gh = (guest_h > (uint32_t)INT32_MAX) ? INT32_MAX : (int32_t)guest_h;

    switch (mode) {
    case RS_SCALE_ONE_TO_ONE:
        if (gw <= avail_w) {
            int32_t l = (avail_w - gw) / 2;
            vp.dst_rect.left = l;
            vp.dst_rect.right = l + gw;
            vp.src_rect.left = 0;
            vp.src_rect.right = gw;
            vp.scroll_max_x = 0;
        } else {
            vp.scroll_max_x = gw - avail_w;
            int32_t sx = scroll_x;
            if (sx < 0) sx = 0;
            if (sx > vp.scroll_max_x) sx = vp.scroll_max_x;
            vp.dst_rect.left = 0;
            vp.dst_rect.right = avail_w;
            vp.src_rect.left = sx;
            vp.src_rect.right = sx + avail_w;
        }
        if (gh <= avail_h) {
            int32_t t = top_inset + (avail_h - gh) / 2;
            vp.dst_rect.top = t;
            vp.dst_rect.bottom = t + gh;
            vp.src_rect.top = 0;
            vp.src_rect.bottom = gh;
            vp.scroll_max_y = 0;
        } else {
            vp.scroll_max_y = gh - avail_h;
            int32_t sy = scroll_y;
            if (sy < 0) sy = 0;
            if (sy > vp.scroll_max_y) sy = vp.scroll_max_y;
            vp.dst_rect.top = top_inset;
            vp.dst_rect.bottom = top_inset + avail_h;
            vp.src_rect.top = sy;
            vp.src_rect.bottom = sy + avail_h;
        }
        vp.integer_scale = 1;
        vp.crisp_nearest = false;
        return vp;

    case RS_SCALE_STRETCH:
        vp.dst_rect = (rs_rect_i32_t){ 0, top_inset, avail_w, top_inset + avail_h };
        vp.src_rect = (rs_rect_i32_t){ 0, 0, gw, gh };
        return vp;

    case RS_SCALE_INTEGER: {
        int32_t sx = avail_w / gw;
        int32_t sy = avail_h / gh;
        int32_t s = (sx < sy) ? sx : sy;
        if (s >= 1) {
            int32_t dw = gw * s;
            int32_t dh = gh * s;
            int32_t l = (avail_w - dw) / 2;
            int32_t t = top_inset + (avail_h - dh) / 2;
            vp.dst_rect = (rs_rect_i32_t){ l, t, l + dw, t + dh };
            vp.src_rect = (rs_rect_i32_t){ 0, 0, gw, gh };
            vp.integer_scale = s;
            vp.crisp_nearest = (s >= 2);
            return vp;
        }
        vp.dst_rect = rs_compute_fit_rect(client_w, client_h, guest_w, guest_h, top_inset);
        vp.src_rect = (rs_rect_i32_t){ 0, 0, gw, gh };
        return vp;
    }

    case RS_SCALE_FIT:
    case RS_SCALE_AUTO_RESIZE:
    default:
        vp.dst_rect = rs_compute_fit_rect(client_w, client_h, guest_w, guest_h, top_inset);
        vp.src_rect = (rs_rect_i32_t){ 0, 0, gw, gh };
        return vp;
    }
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
    int32_t dst_w = vp->dst_rect.right - vp->dst_rect.left;
    int32_t dst_h = vp->dst_rect.bottom - vp->dst_rect.top;
    int32_t src_w = vp->src_rect.right - vp->src_rect.left;
    int32_t src_h = vp->src_rect.bottom - vp->src_rect.top;
    if (dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0) {
        return false;
    }
    if (cx < vp->dst_rect.left || cx >= vp->dst_rect.right ||
        cy < vp->dst_rect.top || cy >= vp->dst_rect.bottom) {
        return false;
    }
    int64_t gx = (int64_t)vp->src_rect.left +
                 (((int64_t)(cx - vp->dst_rect.left) * (int64_t)src_w) / (int64_t)dst_w);
    int64_t gy = (int64_t)vp->src_rect.top +
                 (((int64_t)(cy - vp->dst_rect.top) * (int64_t)src_h) / (int64_t)dst_h);
    if (gx < 0) gx = 0;
    if (gy < 0) gy = 0;
    if (gx >= (int64_t)guest_w) gx = (int64_t)guest_w - 1;
    if (gy >= (int64_t)guest_h) gy = (int64_t)guest_h - 1;
    *out_gx = (uint32_t)gx;
    *out_gy = (uint32_t)gy;
    return true;
}
