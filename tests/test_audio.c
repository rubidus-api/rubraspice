/* SPDX-License-Identifier: MIT */
#include "test_audio.h"

#include "proven.h"
#include "rs_audio.h"
#include "rs_settings.h"
#include "rs_spice_conn.h"
#include "rs_wire.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define AUD_ASSERT(expr)                                                           \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

typedef struct {
    int      starts;
    int      stops;
    int      modes;
    int      datas;
    int      vols;
    int      mutes;
    uint32_t last_ch;
    uint32_t last_freq;
    uint16_t last_mode;
    size_t   last_data_len;
    bool     last_muted;
} test_pb_cb_log_t;

static void pb_cb_start(void *ctx, uint32_t ch, uint32_t freq, uint16_t mode) {
    test_pb_cb_log_t *l = (test_pb_cb_log_t *)ctx;
    ++l->starts;
    l->last_ch = ch;
    l->last_freq = freq;
    l->last_mode = mode;
}
static void pb_cb_stop(void *ctx) { ++((test_pb_cb_log_t *)ctx)->stops; }
static void pb_cb_mode(void *ctx, uint16_t mode) {
    test_pb_cb_log_t *l = (test_pb_cb_log_t *)ctx;
    ++l->modes;
    l->last_mode = mode;
}
static void pb_cb_data(void *ctx, uint32_t t, uint16_t mode, proven_mem_view_t payload) {
    (void)t;
    test_pb_cb_log_t *l = (test_pb_cb_log_t *)ctx;
    ++l->datas;
    l->last_mode = mode;
    l->last_data_len = payload.size;
}
static void pb_cb_vol(void *ctx, uint8_t n, const uint16_t *v) {
    (void)n; (void)v;
    ++((test_pb_cb_log_t *)ctx)->vols;
}
static void pb_cb_mute(void *ctx, bool m) {
    test_pb_cb_log_t *l = (test_pb_cb_log_t *)ctx;
    ++l->mutes;
    l->last_muted = m;
}

static int test_playback_protocol(void) {
    rs_audio_playback_state_t st;
    rs_audio_playback_init(&st);
    AUD_ASSERT(st.mode == RS_SPICE_AUDIO_DATA_MODE_RAW);
    AUD_ASSERT(!st.started);

    test_pb_cb_log_t log = { 0 };
    rs_audio_playback_cbs_t cbs = {
        .on_start = pb_cb_start,
        .on_stop = pb_cb_stop,
        .on_mode = pb_cb_mode,
        .on_data = pb_cb_data,
        .on_volume = pb_cb_vol,
        .on_mute = pb_cb_mute,
    };

    /* Mode RAW & OPUS accepted; INVALID/CELT rejected */
    uint8_t mbuf[6];
    rs_put_u32_le(mbuf + 0, 100u);
    rs_put_u16_le(mbuf + 4, RS_SPICE_AUDIO_DATA_MODE_OPUS);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_MODE,
        (proven_mem_view_t){ .ptr = mbuf, .size = 6u }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.mode == RS_SPICE_AUDIO_DATA_MODE_OPUS && log.modes == 1);

    rs_put_u16_le(mbuf + 4, RS_SPICE_AUDIO_DATA_MODE_CELT_0_5_1);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_MODE,
        (proven_mem_view_t){ .ptr = mbuf, .size = 6u }, &cbs, &log) == PROVEN_ERR_UNSUPPORTED);

    rs_put_u16_le(mbuf + 4, RS_SPICE_AUDIO_DATA_MODE_INVALID);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_MODE,
        (proven_mem_view_t){ .ptr = mbuf, .size = 6u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);

    /* Switch back to RAW */
    rs_put_u16_le(mbuf + 4, RS_SPICE_AUDIO_DATA_MODE_RAW);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_MODE,
        (proven_mem_view_t){ .ptr = mbuf, .size = 6u }, &cbs, &log) == PROVEN_OK);

    /* START valid 48kHz stereo, 44.1kHz mono, and invalid bounds */
    uint8_t sbuf[10];
    rs_put_u32_le(sbuf + 0, 2u);
    rs_put_u16_le(sbuf + 4, RS_SPICE_AUDIO_FMT_S16);
    rs_put_u32_le(sbuf + 6, 48000u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 10u }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.started && st.channels == 2u && st.frequency == 48000u && log.starts == 1);

    rs_put_u32_le(sbuf + 0, 1u);
    rs_put_u32_le(sbuf + 6, 44100u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 10u }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.channels == 1u && st.frequency == 44100u);

    /* Invalid channel count 0 and 3 */
    rs_put_u32_le(sbuf + 0, 0u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 10u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);
    rs_put_u32_le(sbuf + 0, 3u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 10u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);
    /* Invalid format & freq & truncated */
    rs_put_u32_le(sbuf + 0, 2u);
    rs_put_u16_le(sbuf + 4, RS_SPICE_AUDIO_FMT_INVALID);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 10u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);
    rs_put_u16_le(sbuf + 4, RS_SPICE_AUDIO_FMT_S16);
    rs_put_u32_le(sbuf + 6, 100u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 10u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 9u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);

    /* DATA */
    uint8_t dbuf[4 + 40];
    memset(dbuf, 0, sizeof(dbuf));
    rs_put_u32_le(dbuf, 250u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_DATA,
        (proven_mem_view_t){ .ptr = dbuf, .size = 3u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_DATA,
        (proven_mem_view_t){ .ptr = dbuf, .size = sizeof(dbuf) }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.packets_rx == 1u && st.bytes_rx == 40u && st.frames_rx == 20u);
    AUD_ASSERT(log.datas == 1 && log.last_data_len == 40u);

    /* VOLUME (normal, truncated, >8 clamped) */
    uint8_t vbuf[1 + 10 * 2];
    vbuf[0] = 2u;
    rs_put_u16_le(vbuf + 1, 32768u);
    rs_put_u16_le(vbuf + 3, 65535u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_VOLUME,
        (proven_mem_view_t){ .ptr = vbuf, .size = 4u }, &cbs, &log) == PROVEN_ERR_INVALID_FORMAT);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_VOLUME,
        (proven_mem_view_t){ .ptr = vbuf, .size = 5u }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.nvolume == 2u && st.volume[0] == 32768u && st.volume[1] == 65535u);

    vbuf[0] = 10u;
    for (int i = 0; i < 10; ++i) rs_put_u16_le(vbuf + 1 + (size_t)i * 2u, (uint16_t)(1000 + i));
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_VOLUME,
        (proven_mem_view_t){ .ptr = vbuf, .size = sizeof(vbuf) }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.nvolume == RS_AUDIO_MAX_VOL_CHANNELS && st.volume[7] == 1007u);

    /* MUTE, LATENCY, STOP */
    uint8_t mflag = 1u;
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_MUTE,
        (proven_mem_view_t){ .ptr = &mflag, .size = 1u }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.muted && log.last_muted && log.mutes == 1);

    uint8_t lbuf[4];
    rs_put_u32_le(lbuf, 42u);
    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_LATENCY,
        (proven_mem_view_t){ .ptr = lbuf, .size = 4u }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(st.latency_ms == 42u);

    AUD_ASSERT(rs_audio_playback_handle_msg(
        &st, RS_SPICE_MSG_PLAYBACK_STOP,
        (proven_mem_view_t){ .ptr = nullptr, .size = 0u }, &cbs, &log) == PROVEN_OK);
    AUD_ASSERT(!st.started && log.stops == 1);

    return 0;
}

static int test_record_and_encoders(void) {
    rs_audio_record_state_t rst;
    rs_audio_record_init(&rst);
    uint8_t sbuf[10];
    rs_put_u32_le(sbuf + 0, 2u);
    rs_put_u16_le(sbuf + 4, RS_SPICE_AUDIO_FMT_S16);
    rs_put_u32_le(sbuf + 6, 48000u);
    AUD_ASSERT(rs_audio_record_handle_msg(
        &rst, RS_SPICE_MSG_RECORD_START,
        (proven_mem_view_t){ .ptr = sbuf, .size = 10u }, nullptr, nullptr) == PROVEN_OK);
    AUD_ASSERT(rst.started && rst.channels == 2u && rst.frequency == 48000u);

    uint8_t mflag = 1u;
    AUD_ASSERT(rs_audio_record_handle_msg(
        &rst, RS_SPICE_MSG_RECORD_MUTE,
        (proven_mem_view_t){ .ptr = &mflag, .size = 1u }, nullptr, nullptr) == PROVEN_OK);
    AUD_ASSERT(rst.muted);

    AUD_ASSERT(rs_audio_record_handle_msg(
        &rst, RS_SPICE_MSG_RECORD_STOP,
        (proven_mem_view_t){ .ptr = nullptr, .size = 0u }, nullptr, nullptr) == PROVEN_OK);
    AUD_ASSERT(!rst.started);

    uint8_t rmode[6], rmark[4];
    rs_audio_encode_record_mode(1234u, RS_SPICE_AUDIO_DATA_MODE_OPUS, rmode);
    AUD_ASSERT(rs_get_u32_le(rmode + 0) == 1234u);
    AUD_ASSERT(rs_get_u16_le(rmode + 4) == RS_SPICE_AUDIO_DATA_MODE_OPUS);
    rs_audio_encode_record_start_mark(5678u, rmark);
    AUD_ASSERT(rs_get_u32_le(rmark) == 5678u);

    uint8_t pay[4] = { 0x11, 0x22, 0x33, 0x44 };
    uint8_t out[16];
    size_t olen = 0u;
    AUD_ASSERT(rs_audio_encode_record_data(
        99u, (proven_mem_view_t){ .ptr = pay, .size = 4u }, out, 7u, &olen) == PROVEN_ERR_OUT_OF_BOUNDS);
    AUD_ASSERT(rs_audio_encode_record_data(
        99u, (proven_mem_view_t){ .ptr = pay, .size = 4u }, out, sizeof(out), &olen) == PROVEN_OK);
    AUD_ASSERT(olen == 8u && rs_get_u32_le(out) == 99u && memcmp(out + 4, pay, 4u) == 0);
    return 0;
}

static int test_pcm_volume_and_settings_roundtrip(void) {
    uint16_t vols[2] = { 0u, 65535u };
    AUD_ASSERT(fabsf(rs_audio_volume_to_float(0u, nullptr) - 1.0f) < 0.001f);
    AUD_ASSERT(fabsf(rs_audio_volume_to_float(1u, &vols[0]) - 0.0f) < 0.001f);
    AUD_ASSERT(fabsf(rs_audio_volume_to_float(1u, &vols[1]) - 1.0f) < 0.001f);
    AUD_ASSERT(fabsf(rs_audio_volume_to_float(2u, vols) - 0.5f) < 0.001f);

    /* Exact s16 -> f32 -> s16 roundtrip */
    int16_t s_in[4] = { -32768, -12345, 0, 32767 };
    float f_mid[4] = { 0 };
    int16_t s_out[4] = { 0 };
    AUD_ASSERT(rs_audio_pcm_s16_to_f32(s_in, 2u, 2u, f_mid, 2u) == 2u);
    AUD_ASSERT(rs_audio_pcm_f32_to_s16(f_mid, 2u, 2u, s_out, 2u) == 2u);
    AUD_ASSERT(memcmp(s_in, s_out, sizeof(s_in)) == 0);

    /* Mono -> stereo -> mono and NaN/clipping safety */
    int16_t mono[2] = { 1000, -1000 };
    float st_f[4] = { 0 };
    AUD_ASSERT(rs_audio_pcm_s16_to_f32(mono, 2u, 1u, st_f, 2u) == 2u);
    AUD_ASSERT(fabsf(st_f[0] - st_f[1]) < 0.0001f);

    float bad_f[4] = { 2.5f, -2.5f, NAN, INFINITY };
    int16_t clamped[4] = { 0 };
    AUD_ASSERT(rs_audio_pcm_f32_to_s16(bad_f, 2u, 2u, clamped, 2u) == 2u);
    AUD_ASSERT(clamped[0] == 32767 && clamped[1] == -32768 && clamped[2] == 0 && clamped[3] == 0);

    /* INI defaults + roundtrip */
    proven_allocator_t alloc = proven_heap_allocator();
    rs_global_settings_t st;
    rs_settings_defaults(&st);
    AUD_ASSERT(st.audio_playback_enabled == true);
    AUD_ASSERT(st.audio_record_enabled == false);
    st.audio_playback_enabled = false;
    st.audio_record_enabled = true;

    rs_profile_list_t profs;
    rs_profile_list_init(&profs);
    proven_u8str_t ini = { 0 };
    AUD_ASSERT(rs_config_format(&profs, &st, alloc, &ini) == PROVEN_OK);

    rs_profile_list_t out_profs;
    rs_global_settings_t out_st;
    AUD_ASSERT(rs_config_parse(&out_profs, &out_st, proven_u8str_as_view(&ini)) == PROVEN_OK);
    AUD_ASSERT(out_st.audio_playback_enabled == false);
    AUD_ASSERT(out_st.audio_record_enabled == true);
    proven_u8str_destroy(alloc, &ini);

    /* Diag channel & mode names */
    AUD_ASSERT(strcmp(rs_spice_channel_name(RS_SPICE_CH_PLAYBACK), "Playback") == 0);
    AUD_ASSERT(strcmp(rs_spice_channel_name(RS_SPICE_CH_RECORD), "Record") == 0);
    AUD_ASSERT(strcmp(rs_spice_msg_name(RS_SPICE_CH_PLAYBACK, RS_SPICE_MSG_PLAYBACK_DATA), "PLAYBACK_DATA") == 0);
    AUD_ASSERT(strcmp(rs_audio_mode_name(RS_SPICE_AUDIO_DATA_MODE_OPUS), "Opus") == 0);
    return 0;
}

/* 10 ms packets at 48 kHz into a device queue that drains in real time. */
static int test_playback_queue_plan(void) {
    enum { RATE = 48000u, PKT = 480u, BUF = 24000u };
    rs_audio_out_queue_t q = { 0 };
    rs_audio_out_plan_t p = rs_audio_plan_out(&q, 0u, BUF, RATE, PKT);
    AUD_ASSERT(p.silence == 2880u && p.frames == PKT);          /* 60 ms, then the packet */
    p = rs_audio_plan_out(&q, 100u, BUF, RATE, PKT);
    AUD_ASSERT(p.silence == 0u && p.frames == PKT);
    p = rs_audio_plan_out(&q, 19200u - 80u, BUF, RATE, PKT);
    AUD_ASSERT(p.silence == 0u && p.frames == 80u);             /* only up to 400 ms */
    p = rs_audio_plan_out(&q, 19200u, BUF, RATE, PKT);
    AUD_ASSERT(p.silence == 0u && p.frames == 0u);
    p = rs_audio_plan_out(&q, 0u, 480u, RATE, 4800u);
    AUD_ASSERT(p.silence == 240u && p.frames == 240u);          /* a tiny device buffer still plays */
    AUD_ASSERT(rs_audio_plan_out(&q, 0u, 0u, RATE, PKT).frames == 0u);
    AUD_ASSERT(rs_audio_plan_out(nullptr, 0u, BUF, RATE, PKT).frames == 0u);

    /* Packets always up to 50 ms late: no gap. Then a 250 ms stall every 3 s: only the first is heard,
     * and nothing that came late is lost. Then a calm link: one skip brings the delay down again. */
    q = (rs_audio_out_queue_t){ 0 };
    uint32_t queued = 0u, gaps[3] = { 0 }, lost[3] = { 0 }, waiting = 0u;
    for (uint32_t t = 0u; t < 9000u; ++t) {
        uint32_t part = t / 3000u;
        bool held = part == 1u ? t % 300u < 25u : part == 0u && t % 6u != 0u;
        ++waiting;
        for (; !held && waiting > 0u; --waiting) {
            p = rs_audio_plan_out(&q, queued, BUF, RATE, PKT);
            if (t > 0u && p.silence > 0u) ++gaps[part];
            lost[part] += PKT - p.frames;
            queued += p.silence + p.frames;
        }
        queued = queued > PKT ? queued - PKT : 0u;
    }
    AUD_ASSERT(gaps[0] == 0u && lost[0] == 0u);
    AUD_ASSERT(gaps[1] == 1u && lost[1] == 0u);
    AUD_ASSERT(gaps[2] == 0u && lost[2] > 0u && lost[2] <= RATE * 3u / 10u);
    AUD_ASSERT(queued >= RATE * 4u / 100u && queued <= RATE * 8u / 100u);
    return 0;
}

int test_audio_run_all(void) {
    if (test_playback_queue_plan() != 0) return 1;
    if (test_playback_protocol() != 0) return 1;
    if (test_record_and_encoders() != 0) return 1;
    if (test_pcm_volume_and_settings_roundtrip() != 0) return 1;
    printf("rubraspice test_audio: all audio protocol, PCM, and settings tests passed\n");
    return 0;
}
