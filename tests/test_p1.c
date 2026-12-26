/* SPDX-License-Identifier: MIT */
#include "test_p1.h"

#include "rs_rsa_oaep.h"
#include "rs_spice_conn.h"
#include "rs_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define P1_ASSERT(expr)                                                            \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

/* OpenSSL-verified 1024-bit RSA public key (SubjectPublicKeyInfo DER, 162 bytes) */
static const uint8_t k_kat_spki_der[162] = {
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

static const uint8_t k_kat_seed[20] = {
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x20, 0x21, 0x22, 0x23,
};

static const uint8_t k_kat_cipher[128] = {
    0x97, 0x02, 0x46, 0x9f, 0x1e, 0xf7, 0xd2, 0x3c, 0x34, 0xa7, 0xfd, 0x54, 0xf5, 0x28, 0xf3, 0x97,
    0x29, 0xc1, 0x55, 0x82, 0x60, 0xc6, 0x74, 0x6b, 0x7c, 0x54, 0x62, 0xb8, 0x43, 0xf7, 0xd4, 0xea,
    0xe5, 0x90, 0x5e, 0x3a, 0xd3, 0xfa, 0x84, 0x08, 0x8d, 0x4f, 0xef, 0x99, 0x14, 0x1e, 0x7f, 0x27,
    0xb5, 0x16, 0xff, 0x8f, 0x8f, 0x34, 0x0c, 0xc0, 0x89, 0x91, 0x6e, 0xbb, 0xd5, 0x1a, 0xf0, 0xc8,
    0xcc, 0x6c, 0xa1, 0x7a, 0x98, 0xf8, 0x2f, 0x14, 0xc1, 0xf2, 0x30, 0x39, 0x58, 0xf6, 0xe9, 0x94,
    0x05, 0x35, 0xc6, 0x3c, 0x02, 0x08, 0x3a, 0x77, 0x9a, 0x7b, 0x09, 0xcd, 0xa9, 0x44, 0x8a, 0xe1,
    0xd7, 0x90, 0xff, 0x34, 0x06, 0xcf, 0xd7, 0x53, 0x44, 0x64, 0x4b, 0x3f, 0x38, 0x02, 0xcb, 0xe0,
    0xad, 0x46, 0x40, 0xe6, 0x82, 0xaa, 0x46, 0x3d, 0x8e, 0xd8, 0xbe, 0x7c, 0xc8, 0x34, 0x15, 0xb6,
};

static int test_rsa_oaep_kat_and_bounds(void) {
    uint8_t cipher[RS_RSA1024_BYTES] = { 0 };
    const uint8_t msg[] = "spice-test-pw"; /* includes trailing NUL = 14 bytes */
    proven_err_t err = rs_rsa1024_oaep_sha1_encrypt_with_seed(
        (proven_mem_view_t){ .ptr = k_kat_spki_der, .size = sizeof(k_kat_spki_der) },
        (proven_mem_view_t){ .ptr = msg, .size = sizeof(msg) },
        k_kat_seed,
        cipher);
    P1_ASSERT(proven_is_ok(err));
    P1_ASSERT(memcmp(cipher, k_kat_cipher, sizeof(cipher)) == 0);

    /* Randomized encryption should also succeed and produce 128 bytes */
    uint8_t rand_cipher[RS_RSA1024_BYTES] = { 0 };
    err = rs_rsa1024_oaep_sha1_encrypt(
        (proven_mem_view_t){ .ptr = k_kat_spki_der, .size = sizeof(k_kat_spki_der) },
        (proven_mem_view_t){ .ptr = msg, .size = sizeof(msg) },
        rand_cipher);
    P1_ASSERT(proven_is_ok(err));

    /* Plaintext > 86 bytes must fail */
    uint8_t too_long[87] = { 0 };
    err = rs_rsa1024_oaep_sha1_encrypt_with_seed(
        (proven_mem_view_t){ .ptr = k_kat_spki_der, .size = sizeof(k_kat_spki_der) },
        (proven_mem_view_t){ .ptr = too_long, .size = sizeof(too_long) },
        k_kat_seed,
        cipher);
    P1_ASSERT(err == PROVEN_ERR_OUT_OF_BOUNDS);

    /* Corrupt OID must fail */
    uint8_t bad_spki[162];
    memcpy(bad_spki, k_kat_spki_der, sizeof(bad_spki));
    bad_spki[15] ^= 0x01u;
    err = rs_rsa1024_oaep_sha1_encrypt_with_seed(
        (proven_mem_view_t){ .ptr = bad_spki, .size = sizeof(bad_spki) },
        (proven_mem_view_t){ .ptr = msg, .size = sizeof(msg) },
        k_kat_seed,
        cipher);
    P1_ASSERT(err == PROVEN_ERR_UNSUPPORTED);

    return 0;
}

size_t build_link_reply(
    uint8_t *out,
    size_t cap,
    uint32_t err_code,
    uint32_t common_caps,
    uint32_t channel_caps) {
    if (cap < 202u) return 0;
    rs_put_u32_le(out + 0, RS_SPICE_MAGIC);
    rs_put_u32_le(out + 4, RS_SPICE_VERSION_MAJOR);
    rs_put_u32_le(out + 8, RS_SPICE_VERSION_MINOR);
    rs_put_u32_le(out + 12, 186u);
    uint8_t *b = out + 16;
    rs_put_u32_le(b + 0, err_code);
    memcpy(b + 4, k_kat_spki_der, sizeof(k_kat_spki_der));
    rs_put_u32_le(b + 166, 1u);   /* num_common_caps */
    rs_put_u32_le(b + 170, 1u);   /* num_channel_caps */
    rs_put_u32_le(b + 174, 178u); /* caps_offset */
    rs_put_u32_le(b + 178, common_caps);
    rs_put_u32_le(b + 182, channel_caps);
    return 202u;
}

static int test_redlink_decode_and_bounds(void) {
    uint8_t mess[64] = { 0 };
    size_t mess_len = 0;
    P1_ASSERT(rs_spice_link_encode_mess(0, RS_SPICE_CH_MAIN, 0, 0x0bu, nullptr, 0,
                                        mess, sizeof(mess), &mess_len) == PROVEN_OK);
    P1_ASSERT(mess_len == 38u);
    P1_ASSERT(rs_get_u32_le(mess + 0) == RS_SPICE_MAGIC);
    P1_ASSERT(rs_get_u32_le(mess + 12) == 22u);

    uint8_t reply_raw[202];
    size_t rlen = build_link_reply(reply_raw, sizeof(reply_raw), 0, 0x0bu, 0x0fu);
    P1_ASSERT(rlen == 202u);

    rs_spice_link_reply_t rep;
    P1_ASSERT(rs_spice_link_decode_reply(
        (proven_mem_view_t){ .ptr = reply_raw, .size = rlen }, &rep) == PROVEN_OK);
    P1_ASSERT(rep.error == 0u);
    P1_ASSERT(rep.common_caps == 0x0bu);
    P1_ASSERT(rep.channel_caps == 0x0fu);

    /* Bad magic */
    uint8_t bad[202];
    memcpy(bad, reply_raw, sizeof(bad));
    bad[0] = 'X';
    P1_ASSERT(rs_spice_link_decode_reply(
        (proven_mem_view_t){ .ptr = bad, .size = rlen }, &rep) == PROVEN_ERR_INVALID_FORMAT);

    /* Bad version */
    memcpy(bad, reply_raw, sizeof(bad));
    rs_put_u32_le(bad + 4, 99u);
    P1_ASSERT(rs_spice_link_decode_reply(
        (proven_mem_view_t){ .ptr = bad, .size = rlen }, &rep) == PROVEN_ERR_UNSUPPORTED);

    /* Truncated frame */
    P1_ASSERT(rs_spice_link_decode_reply(
        (proven_mem_view_t){ .ptr = reply_raw, .size = 194u }, &rep) == PROVEN_ERR_INVALID_FORMAT);

    /* Overflowing caps count */
    memcpy(bad, reply_raw, sizeof(bad));
    rs_put_u32_le(bad + 16 + 166, 0x40000001u);
    P1_ASSERT(rs_spice_link_decode_reply(
        (proven_mem_view_t){ .ptr = bad, .size = rlen }, &rep) != PROVEN_OK);

    return 0;
}

typedef struct {
    const uint8_t *rx_buf;
    size_t         rx_len;
    size_t         rx_pos;
    bool           timeout_next;
    size_t         timeout_at_pos_plus1; /* non-zero: fire PROVEN_ERR_TIMEOUT once at rx_pos == val-1 */
    uint8_t        tx_buf[1024];
    size_t         tx_len;
} split_mem_transport_t;

static proven_result_size_t split_read_1b(
    void *ctx,
    proven_mem_mut_t dest,
    proven_net_deadline_t until) {
    (void)until;
    split_mem_transport_t *st = ctx;
    if (st->timeout_next) {
        st->timeout_next = false;
        return (proven_result_size_t){ .err = PROVEN_ERR_TIMEOUT, .value = 0 };
    }
    if (st->timeout_at_pos_plus1 > 0u && st->rx_pos == st->timeout_at_pos_plus1 - 1u) {
        st->timeout_at_pos_plus1 = 0u;
        return (proven_result_size_t){ .err = PROVEN_ERR_TIMEOUT, .value = 0 };
    }
    if (st->rx_pos >= st->rx_len) {
        return (proven_result_size_t){ .err = PROVEN_ERR_EOF, .value = 0 };
    }
    if (dest.size == 0) {
        return (proven_result_size_t){ .err = PROVEN_ERR_INVALID_ARG, .value = 0 };
    }
    /* Deliberately yield exactly 1 byte per read to stress split-read handling */
    dest.ptr[0] = st->rx_buf[st->rx_pos++];
    return (proven_result_size_t){ .err = PROVEN_OK, .value = 1u };
}

static proven_result_size_t split_write_1b(
    void *ctx,
    proven_mem_view_t src,
    proven_net_deadline_t until) {
    (void)until;
    split_mem_transport_t *st = ctx;
    if (src.size == 0) {
        return (proven_result_size_t){ .err = PROVEN_OK, .value = 0 };
    }
    if (st->tx_len >= sizeof(st->tx_buf)) {
        return (proven_result_size_t){ .err = PROVEN_ERR_OUT_OF_BOUNDS, .value = 0 };
    }
    st->tx_buf[st->tx_len++] = src.ptr[0];
    return (proven_result_size_t){ .err = PROVEN_OK, .value = 1u };
}

static proven_result_mem_mut_t counting_alloc_fn(
    void *ctx,
    proven_size_t size,
    proven_size_t align) {
    size_t *calls = ctx;
    ++(*calls);
    proven_allocator_t heap = proven_heap_allocator();
    return heap.alloc_fn(heap.ctx, size, align);
}

static proven_result_mem_mut_t counting_realloc_fn(
    void *ctx,
    void *old_ptr,
    proven_size_t old_size,
    proven_size_t new_size,
    proven_size_t align) {
    (void)ctx;
    proven_allocator_t heap = proven_heap_allocator();
    return heap.realloc_fn(heap.ctx, old_ptr, old_size, new_size, align);
}

static void counting_free_fn(void *ctx, void *ptr) {
    (void)ctx;
    proven_allocator_t heap = proven_heap_allocator();
    heap.free_fn(heap.ctx, ptr);
}

static int test_split_read_handshake_and_oversized_guard(void) {
    uint8_t rx[512];
    size_t pos = 0;

    /* 1. SpiceLinkReply (202 bytes) */
    pos += build_link_reply(rx + pos, sizeof(rx) - pos, 0u, 0x0bu, 0x0fu);
    /* 2. auth_result = 0 (4 bytes) */
    rs_put_u32_le(rx + pos, 0u);
    pos += 4u;
    /* 3. Mini header: SET_ACK (type 3, size 8: gen=1, win=20) */
    rs_put_u16_le(rx + pos, RS_SPICE_MSG_SET_ACK);
    rs_put_u32_le(rx + pos + 2, 8u);
    pos += 6u;
    rs_put_u32_le(rx + pos, 1u);
    rs_put_u32_le(rx + pos + 4, 20u);
    pos += 8u;
    /* 4. Mini header: MAIN_INIT (type 103, size 32) */
    rs_put_u16_le(rx + pos, RS_SPICE_MSG_MAIN_INIT);
    rs_put_u32_le(rx + pos + 2, 32u);
    pos += 6u;
    rs_put_u32_le(rx + pos + 0, 0x12345678u); /* session_id */
    rs_put_u32_le(rx + pos + 4, 1u);
    rs_put_u32_le(rx + pos + 8, 3u);
    rs_put_u32_le(rx + pos + 12, 2u);
    rs_put_u32_le(rx + pos + 16, 1u);
    rs_put_u32_le(rx + pos + 20, 10u);
    rs_put_u32_le(rx + pos + 24, 500u);
    rs_put_u32_le(rx + pos + 28, 0u);
    pos += 32u;
    /* 5. Mini header: oversized message (size = 4097 > max_msg_bytes=4096) */
    rs_put_u16_le(rx + pos, RS_SPICE_MSG_NOTIFY);
    rs_put_u32_le(rx + pos + 2, 4097u);
    pos += 6u;

    split_mem_transport_t mem_t = { .rx_buf = rx, .rx_len = pos };
    proven_transport_t t = {
        .ctx = &mem_t,
        .read_fn = split_read_1b,
        .write_fn = split_write_1b,
    };

    rs_spice_handshake_opts_t hs = {
        .password = PROVEN_LIT("secret"),
        .connection_id = 0,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0,
        .max_msg_bytes = 4096u,
    };
    rs_spice_channel_t ch = { 0 };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;
    proven_err_t err = rs_spice_channel_handshake_transport(
        t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr);
    P1_ASSERT(proven_is_ok(err));
    P1_ASSERT(lerr == RS_SPICE_LINK_ERR_OK);
    P1_ASSERT(ch.mini_header == true);
    /* Client sent: 38 (LinkMess) + 4 (AuthMech) + 128 (RSA cipher) = 170 bytes */
    P1_ASSERT(mem_t.tx_len == 170u);
    P1_ASSERT(rs_get_u32_le(mem_t.tx_buf + 38u) == RS_SPICE_COMMON_CAP_AUTH_SPICE);

    size_t alloc_calls = 0;
    proven_allocator_t count_alloc = {
        .alloc_fn = counting_alloc_fn,
        .realloc_fn = counting_realloc_fn,
        .free_fn = counting_free_fn,
        .ctx = &alloc_calls,
    };

    /* Read SET_ACK and reply ACK_SYNC */
    rs_spice_msg_hdr_t hdr;
    proven_mem_t body;
    P1_ASSERT(rs_spice_channel_read_msg(
        &ch, count_alloc, PROVEN_NET_NO_DEADLINE, &hdr, &body) == PROVEN_OK);
    P1_ASSERT(hdr.type == RS_SPICE_MSG_SET_ACK);
    bool handled = false;
    P1_ASSERT(rs_spice_channel_handle_common(
        &ch, &hdr, proven_mem_view_from_owned(body), PROVEN_NET_NO_DEADLINE, &handled) == PROVEN_OK);
    P1_ASSERT(handled == true);
    count_alloc.free_fn(count_alloc.ctx, body.ptr);
    /* ACK_SYNC = 6-byte mini header + 4-byte generation = 10 bytes */
    P1_ASSERT(mem_t.tx_len == 180u);
    P1_ASSERT(rs_get_u16_le(mem_t.tx_buf + 170u) == RS_SPICE_MSGC_ACK_SYNC);

    /* Read MAIN_INIT */
    P1_ASSERT(rs_spice_channel_read_msg(
        &ch, count_alloc, PROVEN_NET_NO_DEADLINE, &hdr, &body) == PROVEN_OK);
    P1_ASSERT(hdr.type == RS_SPICE_MSG_MAIN_INIT);
    rs_spice_main_init_t minit;
    P1_ASSERT(rs_spice_parse_main_init(proven_mem_view_from_owned(body), &minit) == PROVEN_OK);
    P1_ASSERT(minit.session_id == 0x12345678u);
    P1_ASSERT(minit.current_mouse_mode == 2u);
    count_alloc.free_fn(count_alloc.ctx, body.ptr);

    /* Oversized frame must be rejected BEFORE allocating */
    size_t before_oversized = alloc_calls;
    err = rs_spice_channel_read_msg(&ch, count_alloc, PROVEN_NET_NO_DEADLINE, &hdr, &body);
    P1_ASSERT(err == PROVEN_ERR_OVERFLOW);
    P1_ASSERT(alloc_calls == before_oversized);

    rs_spice_channel_close(&ch);

    /* Poll timeout must preserve message framing for subsequent 1-byte split read */
    uint8_t poll_rx[14];
    rs_put_u16_le(poll_rx + 0, RS_SPICE_MSG_PING);
    rs_put_u32_le(poll_rx + 2, 8u);
    rs_put_u32_le(poll_rx + 6, 0xabcdef01u);
    rs_put_u32_le(poll_rx + 10, 12345u);
    split_mem_transport_t poll_mem = {
        .rx_buf = poll_rx,
        .rx_len = sizeof(poll_rx),
        .timeout_next = true,
    };
    proven_transport_t pt = {
        .ctx = &poll_mem,
        .read_fn = split_read_1b,
        .write_fn = split_write_1b,
    };
    rs_spice_channel_t pch = {
        .transport = pt,
        .mini_header = true,
        .max_msg_bytes = 4096u,
    };
    P1_ASSERT(rs_spice_channel_poll_msg(
        &pch, count_alloc, 5u, 100u, &hdr, &body) == PROVEN_ERR_AGAIN);
    P1_ASSERT(poll_mem.rx_pos == 0u);
    P1_ASSERT(rs_spice_channel_poll_msg(
        &pch, count_alloc, 5u, 100u, &hdr, &body) == PROVEN_OK);
    P1_ASSERT(hdr.type == RS_SPICE_MSG_PING && body.size == 8u);
    P1_ASSERT(rs_get_u32_le(body.ptr) == 0xabcdef01u);
    count_alloc.free_fn(count_alloc.ctx, body.ptr);

    /* Mid-body timeout after partial read must return PROVEN_ERR_TIMEOUT (fatal to framing) */
    poll_mem.rx_pos = 0u;
    poll_mem.timeout_next = false;
    poll_mem.timeout_at_pos_plus1 = 3u + 1u; /* time out inside header/body after 3 bytes read */
    P1_ASSERT(rs_spice_channel_poll_msg(
        &pch, count_alloc, 5u, 100u, &hdr, &body) == PROVEN_ERR_TIMEOUT);
    rs_spice_channel_close(&pch);
    return 0;
}

typedef struct {
    size_t   count;
    uint16_t types[4];
    size_t   sizes[4];
    uint32_t first_u32[4];
} msg_list_rec_t;

static proven_err_t test_msg_list_cb(void *ctx, uint16_t sub_type, proven_mem_view_t sub_body) {
    msg_list_rec_t *rec = ctx;
    if (rec->count >= 4u) return PROVEN_ERR_OUT_OF_BOUNDS;
    rec->types[rec->count] = sub_type;
    rec->sizes[rec->count] = sub_body.size;
    rec->first_u32[rec->count] = (sub_body.size >= 4u) ? rs_get_u32_le(sub_body.ptr) : 0u;
    ++rec->count;
    return PROVEN_OK;
}

static int test_msg_list_parser(void) {
    /* Valid 2-submessage SpiceMsgList: count(2) + off0(4) + off1(4) + sub0(6+4) + sub1(6+0) = 26 */
    uint8_t good[26] = { 0 };
    rs_put_u16_le(good + 0, 2u);
    rs_put_u32_le(good + 2, 10u);
    rs_put_u32_le(good + 6, 20u);
    rs_put_u16_le(good + 10, 314u);
    rs_put_u32_le(good + 12, 4u);
    rs_put_u32_le(good + 16, 0x11223344u);
    rs_put_u16_le(good + 20, 102u);
    rs_put_u32_le(good + 22, 0u);

    msg_list_rec_t rec = { 0 };
    P1_ASSERT(rs_spice_dispatch_msg_list(
        (proven_mem_view_t){ .ptr = good, .size = sizeof(good) },
        test_msg_list_cb, &rec) == PROVEN_OK);
    P1_ASSERT(rec.count == 2u);
    P1_ASSERT(rec.types[0] == 314u && rec.sizes[0] == 4u && rec.first_u32[0] == 0x11223344u);
    P1_ASSERT(rec.types[1] == 102u && rec.sizes[1] == 0u);

    /* Out-of-bounds offset */
    uint8_t bad_off[16] = { 0 };
    rs_put_u16_le(bad_off + 0, 1u);
    rs_put_u32_le(bad_off + 2, 12u);
    P1_ASSERT(rs_spice_dispatch_msg_list(
        (proven_mem_view_t){ .ptr = bad_off, .size = sizeof(bad_off) },
        test_msg_list_cb, &rec) == PROVEN_ERR_INVALID_FORMAT);

    /* Truncated submessage payload */
    uint8_t bad_sub[16] = { 0 };
    rs_put_u16_le(bad_sub + 0, 1u);
    rs_put_u32_le(bad_sub + 2, 6u);
    rs_put_u16_le(bad_sub + 6, 101u);
    rs_put_u32_le(bad_sub + 8, 8u);
    P1_ASSERT(rs_spice_dispatch_msg_list(
        (proven_mem_view_t){ .ptr = bad_sub, .size = sizeof(bad_sub) },
        test_msg_list_cb, &rec) == PROVEN_ERR_INVALID_FORMAT);

    return 0;
}

static int test_diag_stages_and_formatting(void) {
    char msg[512];
    rs_spice_channel_t ch = { 0 };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_OK;

    /* 1. VNC/RFB banner at RedLink header */
    {
        const uint8_t rfb[16] = "RFB 003.008\n0000";
        split_mem_transport_t mem_t = { .rx_buf = rfb, .rx_len = sizeof(rfb) };
        proven_transport_t t = { .ctx = &mem_t, .read_fn = split_read_1b, .write_fn = split_write_1b };
        rs_spice_diag_t diag = { 0 };
        rs_spice_handshake_opts_t hs = {
            .channel_type = RS_SPICE_CH_MAIN, .diag = &diag,
        };
        P1_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PROTOCOL);
        P1_ASSERT(diag.stage == RS_SPICE_STAGE_LINK_HEADER);
        P1_ASSERT(diag.have_peer_header);
        rs_spice_format_diag(&diag, "vm.local", 5900u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "VNC/RFB") != nullptr);
        P1_ASSERT(strstr(msg, "RFB ") != nullptr);
    }

    /* 2. TLS ServerHello on plaintext connection */
    {
        const uint8_t tls_rec[16] = { 0x16u, 0x03u, 0x01u, 0x00u, 0x40u };
        split_mem_transport_t mem_t = { .rx_buf = tls_rec, .rx_len = sizeof(tls_rec) };
        proven_transport_t t = { .ctx = &mem_t, .read_fn = split_read_1b, .write_fn = split_write_1b };
        rs_spice_diag_t diag = { 0 };
        rs_spice_handshake_opts_t hs = {
            .channel_type = RS_SPICE_CH_MAIN, .diag = &diag,
        };
        P1_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PROTOCOL);
        P1_ASSERT(diag.stage == RS_SPICE_STAGE_LINK_HEADER);
        rs_spice_format_diag(&diag, "vm.local", 5901u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "TLS") != nullptr);
    }

    /* 3. Wrong SPICE version 1.0 */
    {
        uint8_t bad_ver[16] = { 0 };
        rs_put_u32_le(bad_ver + 0, RS_SPICE_MAGIC);
        rs_put_u32_le(bad_ver + 4, 1u);
        rs_put_u32_le(bad_ver + 8, 0u);
        rs_put_u32_le(bad_ver + 12, RS_SPICE_LINK_REPLY_MIN_BODY);
        split_mem_transport_t mem_t = { .rx_buf = bad_ver, .rx_len = sizeof(bad_ver) };
        proven_transport_t t = { .ctx = &mem_t, .read_fn = split_read_1b, .write_fn = split_write_1b };
        rs_spice_diag_t diag = { 0 };
        rs_spice_handshake_opts_t hs = {
            .channel_type = RS_SPICE_CH_MAIN, .diag = &diag,
        };
        P1_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_UNSUPPORTED);
        P1_ASSERT(diag.stage == RS_SPICE_STAGE_LINK_HEADER);
        rs_spice_format_diag(&diag, "vm.local", 5900u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "1.0") != nullptr);
    }

    /* 4. SpiceLinkReply NEED_SECURED */
    {
        uint8_t rx[256];
        size_t len = build_link_reply(rx, sizeof(rx), RS_SPICE_LINK_ERR_NEED_SECURED, 0x0bu, 0u);
        split_mem_transport_t mem_t = { .rx_buf = rx, .rx_len = len };
        proven_transport_t t = { .ctx = &mem_t, .read_fn = split_read_1b, .write_fn = split_write_1b };
        rs_spice_diag_t diag = { 0 };
        rs_spice_handshake_opts_t hs = {
            .channel_type = RS_SPICE_CH_MAIN, .diag = &diag,
        };
        P1_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PERMISSION);
        P1_ASSERT(diag.stage == RS_SPICE_STAGE_LINK_REPLY);
        P1_ASSERT(diag.link_err == RS_SPICE_LINK_ERR_NEED_SECURED);
        rs_spice_format_diag(&diag, "vm.local", 5900u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "NEED_SECURED") != nullptr);
        P1_ASSERT(strstr(msg, "TLS") != nullptr);
    }

    /* 5. SpiceLinkReply NEED_UNSECURED */
    {
        uint8_t rx[256];
        size_t len = build_link_reply(rx, sizeof(rx), RS_SPICE_LINK_ERR_NEED_UNSECURED, 0x0bu, 0u);
        split_mem_transport_t mem_t = { .rx_buf = rx, .rx_len = len };
        proven_transport_t t = { .ctx = &mem_t, .read_fn = split_read_1b, .write_fn = split_write_1b };
        rs_spice_diag_t diag = { 0 };
        rs_spice_handshake_opts_t hs = {
            .channel_type = RS_SPICE_CH_DISPLAY, .diag = &diag,
        };
        P1_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PERMISSION);
        P1_ASSERT(diag.stage == RS_SPICE_STAGE_LINK_REPLY);
        P1_ASSERT(diag.link_err == RS_SPICE_LINK_ERR_NEED_UNSECURED);
        rs_spice_format_diag(&diag, "vm.local", 5905u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "NEED_UNSECURED") != nullptr);
    }

    /* 6. Server offering only AUTH_SELECTION | AUTH_SASL */
    {
        uint8_t rx[256];
        uint32_t sasl_caps = (1u << RS_SPICE_COMMON_CAP_AUTH_SELECTION) | (1u << RS_SPICE_COMMON_CAP_AUTH_SASL);
        size_t len = build_link_reply(rx, sizeof(rx), RS_SPICE_LINK_ERR_OK, sasl_caps, 0u);
        split_mem_transport_t mem_t = { .rx_buf = rx, .rx_len = len };
        proven_transport_t t = { .ctx = &mem_t, .read_fn = split_read_1b, .write_fn = split_write_1b };
        rs_spice_diag_t diag = { 0 };
        rs_spice_handshake_opts_t hs = {
            .channel_type = RS_SPICE_CH_MAIN, .diag = &diag,
        };
        P1_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_UNSUPPORTED);
        P1_ASSERT(diag.stage == RS_SPICE_STAGE_AUTH_MECH);
        rs_spice_format_diag(&diag, "vm.local", 5900u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "SASL") != nullptr);
    }

    /* 7. Auth result PERMISSION_DENIED */
    {
        uint8_t rx[256];
        size_t pos = build_link_reply(rx, sizeof(rx), RS_SPICE_LINK_ERR_OK, 0x0bu, 0u);
        rs_put_u32_le(rx + pos, RS_SPICE_LINK_ERR_PERMISSION_DENIED);
        pos += 4u;
        split_mem_transport_t mem_t = { .rx_buf = rx, .rx_len = pos };
        proven_transport_t t = { .ctx = &mem_t, .read_fn = split_read_1b, .write_fn = split_write_1b };
        rs_spice_diag_t diag = { 0 };
        rs_spice_handshake_opts_t hs = {
            .password = PROVEN_LIT("wrongpw"),
            .channel_type = RS_SPICE_CH_MAIN,
            .diag = &diag,
        };
        P1_ASSERT(rs_spice_channel_handshake_transport(t, &hs, PROVEN_NET_NO_DEADLINE, &ch, &lerr) == PROVEN_ERR_PERMISSION);
        P1_ASSERT(diag.stage == RS_SPICE_STAGE_AUTH_RESULT);
        P1_ASSERT(diag.link_err == RS_SPICE_LINK_ERR_PERMISSION_DENIED);
        rs_spice_format_diag(&diag, "vm.local", 5900u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "PERMISSION_DENIED") != nullptr);
        P1_ASSERT(strstr(msg, "password") != nullptr);
    }

    /* 8. Transport-level formatters: DNS, TCP REFUSED, TLS UNTRUSTED/NAME_MISMATCH/PROTOCOL */
    {
        rs_spice_diag_t d = {
            .stage = RS_SPICE_STAGE_DNS_RESOLVE,
            .err = PROVEN_ERR_NOT_FOUND,
            .channel_type = RS_SPICE_CH_MAIN,
        };
        rs_spice_format_diag(&d, "bad..host", 5900u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "dns_resolve") != nullptr);
        P1_ASSERT(strstr(msg, "PROVEN_ERR_NOT_FOUND") != nullptr);

        d.stage = RS_SPICE_STAGE_TCP_CONNECT;
        d.err = PROVEN_ERR_REFUSED;
        rs_spice_format_diag(&d, "127.0.0.1", 5999u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "refused") != nullptr);
        P1_ASSERT(strstr(msg, "PROVEN_ERR_REFUSED") != nullptr);

        d.stage = RS_SPICE_STAGE_TLS_HANDSHAKE;
        d.err = PROVEN_ERR_UNTRUSTED;
        rs_spice_format_diag(&d, "vm.local", 5901u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "untrusted") != nullptr);

        d.err = PROVEN_ERR_NAME_MISMATCH;
        rs_spice_format_diag(&d, "vm.local", 5901u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "hostname") != nullptr);

        d.err = PROVEN_ERR_PROTOCOL;
        rs_spice_format_diag(&d, "vm.local", 5905u, msg, sizeof(msg));
        P1_ASSERT(strstr(msg, "plaintext") != nullptr);
    }

    return 0;
}

#ifndef _WIN32
typedef struct {
    proven_net_listener_t  listener;
    proven_tls_config_t   *tls_cfg;
    int                    total_conns;
    int                    plaintext_seen;
} tls_test_srv_t;

static void *tls_test_server_thread(void *arg) {
    tls_test_srv_t *srv = arg;
    proven_allocator_t alloc = proven_heap_allocator();

    for (int i = 0; i < srv->total_conns; ++i) {
        proven_net_conn_t conn = { 0 };
        proven_net_deadline_t until = proven_net_deadline_in(5000);
        if (!proven_is_ok(proven_net_accept(&srv->listener, until, &conn, nullptr))) {
            break;
        }
        proven_transport_t plain = proven_net_conn_transport(&conn);
        proven_transport_t tls = { 0 };
        proven_err_t terr = proven_tls_transport_server(plain, srv->tls_cfg, until, &tls);
        if (!proven_is_ok(terr)) {
            /* Verify client did NOT fall back to sending plaintext REDQ */
            uint8_t peek[4] = { 0 };
            proven_result_size_t pr = proven_net_read(&conn, (proven_mem_mut_t){ .ptr = peek, .size = 4 }, proven_net_deadline_in(50));
            if (proven_is_ok(pr.err) && pr.value >= 4 && memcmp(peek, "REDQ", 4) == 0) {
                srv->plaintext_seen = 1;
            }
            (void)proven_net_close(&conn);
            continue;
        }

        /* Read 38-byte SpiceLinkMess (with 0 channel caps) */
        uint8_t lm[38];
        if (!proven_is_ok(rs_read_exact(tls, lm, sizeof(lm), until))) {
            (void)proven_transport_close(tls);
            continue;
        }
        uint8_t ch_id = lm[16 + 5];

        uint8_t rep[202];
        size_t rlen = build_link_reply(rep, sizeof(rep), 0u, 0x0bu, 0x0fu);
        if (!proven_is_ok(rs_write_all(tls, rep, rlen, until))) {
            (void)proven_transport_close(tls);
            continue;
        }

        uint8_t mech[4];
        uint8_t cipher[RS_RSA1024_BYTES];
        if (!proven_is_ok(rs_read_exact(tls, mech, sizeof(mech), until)) ||
            !proven_is_ok(rs_read_exact(tls, cipher, sizeof(cipher), until))) {
            (void)proven_transport_close(tls);
            continue;
        }

        uint8_t auth_res[4];
        if (ch_id == 99u) {
            rs_put_u32_le(auth_res, RS_SPICE_LINK_ERR_PERMISSION_DENIED);
            (void)rs_write_all(tls, auth_res, sizeof(auth_res), until);
            (void)proven_transport_close(tls);
            continue;
        }

        rs_put_u32_le(auth_res, RS_SPICE_LINK_ERR_OK);
        (void)rs_write_all(tls, auth_res, sizeof(auth_res), until);

        /* Send MAIN_INIT so client verifies decrypted application data */
        uint8_t main_init[6u + 32u] = { 0 };
        rs_put_u16_le(main_init + 0, RS_SPICE_MSG_MAIN_INIT);
        rs_put_u32_le(main_init + 2, 32u);
        rs_put_u32_le(main_init + 6, 0x0badc0deu);
        (void)rs_write_all(tls, main_init, sizeof(main_init), until);
        (void)proven_transport_close(tls);
    }
    (void)alloc;
    return nullptr;
}

static proven_err_t read_file_u8str(
    proven_allocator_t alloc,
    const char *path,
    proven_u8str_t *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return PROVEN_ERR_NOT_FOUND;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return PROVEN_ERR_IO; }
    long sz = ftell(f);
    if (sz <= 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return PROVEN_ERR_IO; }
    proven_result_u8str_t res = proven_u8str_create(alloc, (proven_size_t)sz + 1u);
    if (!proven_is_ok(res.err)) { fclose(f); return res.err; }
    proven_u8str_t s = res.value;
    uint8_t *tmp = malloc((size_t)sz);
    if (!tmp) { proven_u8str_destroy(alloc, &s); fclose(f); return PROVEN_ERR_NOMEM; }
    size_t n = fread(tmp, 1u, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) { free(tmp); proven_u8str_destroy(alloc, &s); return PROVEN_ERR_IO; }
    proven_err_t err = proven_u8str_append(&s, (proven_u8str_view_t){ .ptr = tmp, .size = n });
    free(tmp);
    if (!proven_is_ok(err)) { proven_u8str_destroy(alloc, &s); return err; }
    *out = s;
    return PROVEN_OK;
}

static int test_tls_verify_and_negative_cases(void) {
    char tmpdir[] = "/tmp/rubraspice_tls_XXXXXX";
    P1_ASSERT(mkdtemp(tmpdir) != nullptr);

    char cmd[2048];
    snprintf(
        cmd, sizeof(cmd),
        "openssl ecparam -name prime256v1 -genkey -noout -out %s/ca1.key 2>/dev/null && "
        "openssl req -x509 -new -key %s/ca1.key -subj '/CN=RubraCA1' -days 1 -out %s/ca1.pem 2>/dev/null && "
        "openssl ecparam -name prime256v1 -genkey -noout -out %s/ca2.key 2>/dev/null && "
        "openssl req -x509 -new -key %s/ca2.key -subj '/CN=RubraCA2' -days 1 -out %s/ca2.pem 2>/dev/null && "
        "openssl ecparam -name prime256v1 -genkey -noout -out %s/srv.key 2>/dev/null && "
        "openssl req -new -key %s/srv.key -subj '/CN=spice.test' -out %s/srv.csr 2>/dev/null && "
        "printf 'subjectAltName=DNS:spice.test\\nextendedKeyUsage=serverAuth\\n' > %s/ext.cnf && "
        "openssl x509 -req -in %s/srv.csr -CA %s/ca1.pem -CAkey %s/ca1.key -CAcreateserial "
        "-days 1 -extfile %s/ext.cnf -out %s/srv.pem 2>/dev/null",
        tmpdir, tmpdir, tmpdir, tmpdir, tmpdir, tmpdir,
        tmpdir, tmpdir, tmpdir, tmpdir, tmpdir, tmpdir, tmpdir, tmpdir, tmpdir);
    int rc = system(cmd);
    P1_ASSERT(rc == 0);

    proven_allocator_t alloc = proven_heap_allocator();
    char p_ca1[512], p_ca2[512], p_srv[512], p_skey[512];
    snprintf(p_ca1, sizeof(p_ca1), "%s/ca1.pem", tmpdir);
    snprintf(p_ca2, sizeof(p_ca2), "%s/ca2.pem", tmpdir);
    snprintf(p_srv, sizeof(p_srv), "%s/srv.pem", tmpdir);
    snprintf(p_skey, sizeof(p_skey), "%s/srv.key", tmpdir);

    proven_u8str_t ca1 = { 0 }, ca2 = { 0 }, srv_cert = { 0 }, srv_key = { 0 };
    P1_ASSERT(proven_is_ok(read_file_u8str(alloc, p_ca1, &ca1)));
    P1_ASSERT(proven_is_ok(read_file_u8str(alloc, p_ca2, &ca2)));
    P1_ASSERT(proven_is_ok(read_file_u8str(alloc, p_srv, &srv_cert)));
    P1_ASSERT(proven_is_ok(read_file_u8str(alloc, p_skey, &srv_key)));

    /* Remove temp files immediately before running TLS tests */
    char rm_cmd[600];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", tmpdir);
    if (system(rm_cmd) != 0) fprintf(stderr, "cleanup failed\n");

    proven_tls_options_t srv_opts = {
        .alloc = alloc,
        .certificate_pem = proven_mem_view_from_u8(proven_u8str_as_view(&srv_cert)),
        .private_key_pem = proven_mem_view_from_u8(proven_u8str_as_view(&srv_key)),
        .min_version = PROVEN_TLS_VERSION_1_2,
        .max_version = PROVEN_TLS_VERSION_1_3,
    };
    proven_tls_config_t *srv_cfg = nullptr;
    P1_ASSERT(proven_is_ok(proven_tls_config_create(&srv_opts, &srv_cfg)));

    proven_net_listener_t listener = { 0 };
    proven_net_addr_t bound = { 0 };
    P1_ASSERT(proven_is_ok(proven_net_listen(
        proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), 8, &listener, &bound)));

    tls_test_srv_t srv = {
        .listener = listener,
        .tls_cfg = srv_cfg,
        .total_conns = 4,
    };
    pthread_t th;
    P1_ASSERT(pthread_create(&th, nullptr, tls_test_server_thread, &srv) == 0);

    rs_spice_channel_t ch = { 0 };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;

    /* 1. Valid CA1 + valid hostname -> OK + MAIN_INIT */
    rs_spice_connect_options_t opt_ok = {
        .host = PROVEN_LIT("127.0.0.1"),
        .port = bound.port,
        .password = PROVEN_LIT("pw"),
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0,
        .timeout_ms = 3000,
        .use_tls = true,
        .ca_pem = proven_mem_view_from_u8(proven_u8str_as_view(&ca1)),
        .tls_hostname = PROVEN_LIT("spice.test"),
    };
    P1_ASSERT(rs_spice_channel_connect(alloc, &opt_ok, &ch, &lerr) == PROVEN_OK);
    P1_ASSERT(lerr == RS_SPICE_LINK_ERR_OK);
    rs_spice_msg_hdr_t hdr;
    proven_mem_t body;
    P1_ASSERT(rs_spice_channel_read_msg(
        &ch, alloc, proven_net_deadline_in(3000), &hdr, &body) == PROVEN_OK);
    P1_ASSERT(hdr.type == RS_SPICE_MSG_MAIN_INIT);
    rs_spice_main_init_t mi;
    P1_ASSERT(rs_spice_parse_main_init(proven_mem_view_from_owned(body), &mi) == PROVEN_OK);
    P1_ASSERT(mi.session_id == 0x0badc0deu);
    alloc.free_fn(alloc.ctx, body.ptr);
    rs_spice_channel_close(&ch);

    /* 2. Untrusted CA2 -> PROVEN_ERR_UNTRUSTED (no plaintext fallback) */
    rs_spice_connect_options_t opt_bad_ca = opt_ok;
    opt_bad_ca.ca_pem = proven_mem_view_from_u8(proven_u8str_as_view(&ca2));
    P1_ASSERT(rs_spice_channel_connect(alloc, &opt_bad_ca, &ch, &lerr) == PROVEN_ERR_UNTRUSTED);

    /* 3. Wrong hostname -> PROVEN_ERR_NAME_MISMATCH */
    rs_spice_connect_options_t opt_bad_host = opt_ok;
    opt_bad_host.tls_hostname = PROVEN_LIT("wrong.test");
    P1_ASSERT(rs_spice_channel_connect(alloc, &opt_bad_host, &ch, &lerr) == PROVEN_ERR_NAME_MISMATCH);

    /* 4. Wrong ticket (simulated via channel_id=99) -> PERMISSION_DENIED */
    rs_spice_connect_options_t opt_bad_pw = opt_ok;
    opt_bad_pw.channel_id = 99u;
    P1_ASSERT(rs_spice_channel_connect(alloc, &opt_bad_pw, &ch, &lerr) == PROVEN_ERR_PERMISSION);
    P1_ASSERT(lerr == RS_SPICE_LINK_ERR_PERMISSION_DENIED);

    /* Plaintext without explicit opt-in must be rejected before connecting */
    rs_spice_connect_options_t opt_implicit_plain = opt_ok;
    opt_implicit_plain.use_tls = false;
    opt_implicit_plain.allow_insecure_plaintext = false;
    P1_ASSERT(rs_spice_channel_connect(alloc, &opt_implicit_plain, &ch, &lerr) == PROVEN_ERR_INVALID_ARG);

    pthread_join(th, nullptr);
    P1_ASSERT(srv.plaintext_seen == 0);
    (void)proven_net_listener_close(&srv.listener);
    proven_tls_config_destroy(srv_cfg);
    proven_u8str_destroy(alloc, &ca1);
    proven_u8str_destroy(alloc, &ca2);
    proven_u8str_destroy(alloc, &srv_cert);
    proven_u8str_destroy(alloc, &srv_key);
    return 0;
}
#endif

int test_p1_run_all(void) {
    if (test_rsa_oaep_kat_and_bounds() != 0) return 1;
    if (test_redlink_decode_and_bounds() != 0) return 1;
    if (test_split_read_handshake_and_oversized_guard() != 0) return 1;
    if (test_msg_list_parser() != 0) return 1;
    if (test_diag_stages_and_formatting() != 0) return 1;
#ifndef _WIN32
    if (test_tls_verify_and_negative_cases() != 0) return 1;
#endif
    printf("rubraspice test_p1: all unit and TLS negative tests passed\n");
    return 0;
}

static int parse_env_file(
    char *host, size_t host_cap,
    uint16_t *out_port,
    char *pw, size_t pw_cap) {
    FILE *f = fopen("secrets/spice-test.env", "rb");
    if (!f) {
        fprintf(stderr, "live-p1: missing secrets/spice-test.env\n");
        return 1;
    }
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
    if (host[0] == '\0' || *out_port == 0 || pw[0] == '\0') {
        fprintf(stderr, "live-p1: incomplete secrets/spice-test.env\n");
        return 1;
    }
    return 0;
}

int test_p1_run_live(void) {
    char host[128];
    char pw[128];
    uint16_t port = 0;
    if (parse_env_file(host, sizeof(host), &port, pw, sizeof(pw)) != 0) {
        return 1;
    }

    proven_allocator_t alloc = proven_heap_allocator();
    rs_spice_channel_t ch_bad = { 0 };
    rs_spice_link_err_t lerr = RS_SPICE_LINK_ERR_ERROR;

    /* Test A: deliberately wrong password must fail with PERMISSION_DENIED */
    rs_spice_connect_options_t opt_bad = {
        .host = proven_u8str_view_from_cstr(host),
        .port = port,
        .password = PROVEN_LIT("__rubraspice_wrong_password__"),
        .connection_id = 0,
        .channel_type = RS_SPICE_CH_MAIN,
        .channel_id = 0,
        .timeout_ms = 5000,
        .use_tls = false,
        .allow_insecure_plaintext = true,
    };
    proven_err_t err = rs_spice_channel_connect(alloc, &opt_bad, &ch_bad, &lerr);
    printf("live-p1 negative-auth: err=%d link_err=%u\n", (int)err, (unsigned)lerr);
    P1_ASSERT(err == PROVEN_ERR_PERMISSION);
    P1_ASSERT(lerr == RS_SPICE_LINK_ERR_PERMISSION_DENIED || lerr == RS_SPICE_LINK_ERR_ERROR);

    /* Test B: valid auth on Main channel */
    rs_spice_channel_t main_ch = { 0 };
    rs_spice_connect_options_t opt_main = opt_bad;
    opt_main.password = proven_u8str_view_from_cstr(pw);
    err = rs_spice_channel_connect(alloc, &opt_main, &main_ch, &lerr);
    P1_ASSERT(proven_is_ok(err));
    P1_ASSERT(lerr == RS_SPICE_LINK_ERR_OK);

    rs_spice_main_init_t minit = { 0 };
    rs_spice_channel_id_t channels[16] = { 0 };
    size_t n_channels = 0;
    bool got_init = false;
    bool got_list = false;
    bool sent_attach = false;

    proven_net_deadline_t dl = proven_net_deadline_in(5000);
    for (int step = 0; step < 32 && !(got_init && got_list); ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        err = rs_spice_channel_read_msg(&main_ch, alloc, dl, &hdr, &body);
        P1_ASSERT(proven_is_ok(err));
        bool handled = false;
        err = rs_spice_channel_handle_common(
            &main_ch, &hdr, proven_mem_view_from_owned(body), dl, &handled);
        P1_ASSERT(proven_is_ok(err));
        if (!handled) {
            if (hdr.type == RS_SPICE_MSG_MAIN_INIT) {
                P1_ASSERT(rs_spice_parse_main_init(
                    proven_mem_view_from_owned(body), &minit) == PROVEN_OK);
                got_init = true;
                printf("live-p1 main-init: session_id=0x%08x display_hint=%u mouse_modes=0x%x cur_mouse=%u agent=%u\n",
                       minit.session_id, minit.display_channels_hint,
                       minit.supported_mouse_modes, minit.current_mouse_mode,
                       minit.agent_connected);
                if (!sent_attach) {
                    P1_ASSERT(rs_spice_main_send_attach_channels(&main_ch, dl) == PROVEN_OK);
                    sent_attach = true;
                }
            } else if (hdr.type == RS_SPICE_MSG_MAIN_CHANNELS_LIST) {
                P1_ASSERT(rs_spice_parse_channels_list(
                    proven_mem_view_from_owned(body), channels, 16u, &n_channels) == PROVEN_OK);
                got_list = true;
                printf("live-p1 channels-list (count=%zu):", n_channels);
                for (size_t i = 0; i < n_channels && i < 16u; ++i) {
                    printf(" (%u:%u)", (unsigned)channels[i].type, (unsigned)channels[i].id);
                }
                printf("\n");
            }
        }
        if (body.size > 0) {
            alloc.free_fn(alloc.ctx, body.ptr);
        }
    }
    P1_ASSERT(got_init && got_list);

    /* Test C: Display channel handshake + message inventory */
    rs_spice_channel_t disp_ch = { 0 };
    rs_spice_connect_options_t opt_disp = opt_main;
    opt_disp.connection_id = minit.session_id;
    opt_disp.channel_type = RS_SPICE_CH_DISPLAY;
    opt_disp.channel_id = 0;
    err = rs_spice_channel_connect(alloc, &opt_disp, &disp_ch, &lerr);
    P1_ASSERT(proven_is_ok(err));
    P1_ASSERT(lerr == RS_SPICE_LINK_ERR_OK);

    proven_net_deadline_t disp_dl = proven_net_deadline_in(2000);
    P1_ASSERT(rs_spice_display_send_init(&disp_ch, 0, 0, 0, 0, disp_dl) == PROVEN_OK);

    int disp_msgs = 0;
    for (int step = 0; step < 64; ++step) {
        rs_spice_msg_hdr_t hdr;
        proven_mem_t body;
        err = rs_spice_channel_read_msg(&disp_ch, alloc, disp_dl, &hdr, &body);
        if (err == PROVEN_ERR_TIMEOUT) {
            break;
        }
        P1_ASSERT(proven_is_ok(err));
        ++disp_msgs;
        bool handled = false;
        err = rs_spice_channel_handle_common(
            &disp_ch, &hdr, proven_mem_view_from_owned(body), disp_dl, &handled);
        P1_ASSERT(proven_is_ok(err));

        if (!handled) {
            if (hdr.type == RS_SPICE_MSG_DISPLAY_SURFACE_CREATE && body.size >= 20u) {
                uint32_t sid = rs_get_u32_le(body.ptr + 0);
                uint32_t w = rs_get_u32_le(body.ptr + 4);
                uint32_t h = rs_get_u32_le(body.ptr + 8);
                uint32_t fmt = rs_get_u32_le(body.ptr + 12);
                uint32_t flags = rs_get_u32_le(body.ptr + 16);
                printf("live-p1 display: SURFACE_CREATE id=%u %ux%u fmt=%u flags=0x%x\n",
                       sid, w, h, fmt, flags);
            } else {
                printf("live-p1 display: msg type=%u size=%u\n",
                       (unsigned)hdr.type, (unsigned)hdr.size);
            }
        }
        if (body.size > 0) {
            alloc.free_fn(alloc.ctx, body.ptr);
        }
    }
    printf("live-p1 display-summary: total_msgs=%d PASS\n", disp_msgs);

    rs_spice_channel_close(&disp_ch);
    rs_spice_channel_close(&main_ch);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)pw, .size = sizeof(pw) });
    return 0;
}
