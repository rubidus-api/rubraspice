/* SPDX-License-Identifier: MIT */
#include "test_multimon.h"

#include "proven.h"
#include "rs_display.h"
#include "rs_spice_proto.h"
#include "rs_vdagent.h"
#include "rs_wire.h"

#include <stdio.h>
#include <string.h>

#define ASSERT_TRUE(expr)                                                          \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);        \
            return 1;                                                              \
        }                                                                          \
    } while (0)

static int test_vdagent_monitors_multi(void) {
    /* 1-monitor encode/parse */
    rs_vdagent_mon_cfg_t m1 = { .width = 1920u, .height = 1080u, .depth = 32u, .x = 0, .y = 0 };
    uint8_t buf[8u + RS_VD_AGENT_MAX_MONITORS * 20u];
    size_t len = 0u;
    ASSERT_TRUE(proven_is_ok(rs_vdagent_encode_monitors_config_multi(&m1, 1u, 1u, buf, sizeof(buf), &len)));
    ASSERT_TRUE(len == 28u);

    rs_vdagent_mon_cfg_t parsed[RS_VD_AGENT_MAX_MONITORS];
    size_t pcount = 0u;
    uint32_t pflags = 0u;
    ASSERT_TRUE(proven_is_ok(rs_vdagent_parse_monitors_config_multi(
        (proven_mem_view_t){ .ptr = buf, .size = len },
        parsed, RS_VD_AGENT_MAX_MONITORS, &pcount, &pflags)));
    ASSERT_TRUE(pcount == 1u);
    ASSERT_TRUE(pflags == 1u);
    ASSERT_TRUE(parsed[0].width == 1920u && parsed[0].height == 1080u &&
                parsed[0].depth == 32u && parsed[0].x == 0 && parsed[0].y == 0);

    /* 2-monitor + negative/positive offsets */
    rs_vdagent_mon_cfg_t m2[2] = {
        { .width = 1920u, .height = 1080u, .depth = 32u, .x = -1920, .y = 120 },
        { .width = 1280u, .height = 720u,  .depth = 32u, .x = 0,     .y = 0 },
    };
    ASSERT_TRUE(proven_is_ok(rs_vdagent_encode_monitors_config_multi(m2, 2u, 0u, buf, sizeof(buf), &len)));
    ASSERT_TRUE(len == 48u);
    ASSERT_TRUE(proven_is_ok(rs_vdagent_parse_monitors_config_multi(
        (proven_mem_view_t){ .ptr = buf, .size = len },
        parsed, RS_VD_AGENT_MAX_MONITORS, &pcount, &pflags)));
    ASSERT_TRUE(pcount == 2u && pflags == 0u);
    ASSERT_TRUE(parsed[0].x == -1920 && parsed[0].y == 120);
    ASSERT_TRUE(parsed[1].width == 1280u && parsed[1].height == 720u);

    /* 4-monitor + sparse 0x0 disabled head */
    rs_vdagent_mon_cfg_t m4[4] = {
        { .width = 1920u, .height = 1080u, .depth = 32u, .x = 0,    .y = 0 },
        { .width = 0u,    .height = 0u,    .depth = 32u, .x = 0,    .y = 0 },
        { .width = 1600u, .height = 900u,  .depth = 24u, .x = 1920, .y = 0 },
        { .width = 1280u, .height = 1024u, .depth = 32u, .x = 3520, .y = 64 },
    };
    ASSERT_TRUE(proven_is_ok(rs_vdagent_encode_monitors_config_multi(m4, 4u, 3u, buf, sizeof(buf), &len)));
    ASSERT_TRUE(len == 88u);
    ASSERT_TRUE(proven_is_ok(rs_vdagent_parse_monitors_config_multi(
        (proven_mem_view_t){ .ptr = buf, .size = len },
        parsed, RS_VD_AGENT_MAX_MONITORS, &pcount, &pflags)));
    ASSERT_TRUE(pcount == 4u && pflags == 3u);
    ASSERT_TRUE(parsed[1].width == 0u && parsed[1].height == 0u);
    ASSERT_TRUE(parsed[2].depth == 24u && parsed[2].x == 1920);
    ASSERT_TRUE(parsed[3].height == 1024u && parsed[3].y == 64);

    /* Bounds & invalid arguments */
    ASSERT_TRUE(!proven_is_ok(rs_vdagent_encode_monitors_config_multi(&m1, 0u, 0u, buf, sizeof(buf), &len)));
    ASSERT_TRUE(!proven_is_ok(rs_vdagent_encode_monitors_config_multi(m4, RS_VD_AGENT_MAX_MONITORS + 1u, 0u, buf, sizeof(buf), &len)));
    ASSERT_TRUE(!proven_is_ok(rs_vdagent_encode_monitors_config_multi(m4, 2u, 0u, buf, 47u, &len)));
    ASSERT_TRUE(!proven_is_ok(rs_vdagent_parse_monitors_config_multi(
        (proven_mem_view_t){ .ptr = buf, .size = 47u },
        parsed, RS_VD_AGENT_MAX_MONITORS, &pcount, &pflags)));
    return 0;
}

static void put_head_wire(
    uint8_t *dst,
    uint32_t id,
    uint32_t sid,
    uint32_t w,
    uint32_t h,
    uint32_t x,
    uint32_t y,
    uint32_t flags) {
    rs_put_u32_le(dst + 0u, id);
    rs_put_u32_le(dst + 4u, sid);
    rs_put_u32_le(dst + 8u, w);
    rs_put_u32_le(dst + 12u, h);
    rs_put_u32_le(dst + 16u, x);
    rs_put_u32_le(dst + 20u, y);
    rs_put_u32_le(dst + 24u, flags);
}

static int test_display_monitors_config(void) {
    rs_display_state_t disp;
    rs_display_init(&disp, proven_heap_allocator(), RS_DISPLAY_DEFAULT_QUOTA);

    /* Create primary surface 0 of 3840x1080 */
    uint8_t sc[20];
    rs_put_u32_le(sc + 0u, 0u);
    rs_put_u32_le(sc + 4u, 3840u);
    rs_put_u32_le(sc + 8u, 1080u);
    rs_put_u32_le(sc + 12u, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16u, RS_SPICE_SURFACE_FLAG_PRIMARY);
    ASSERT_TRUE(proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) })));

    /* 2-head MONITORS_CONFIG */
    uint8_t mc2[4u + 2u * 28u];
    rs_put_u16_le(mc2 + 0u, 2u);
    rs_put_u16_le(mc2 + 2u, 4u);
    put_head_wire(mc2 + 4u,       0u, 0u, 1920u, 1080u, 0u,    0u, 0u);
    put_head_wire(mc2 + 4u + 28u, 1u, 0u, 1280u, 720u,  1920u, 0u, 0u);
    uint32_t gen0 = disp.heads_generation;
    ASSERT_TRUE(proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG,
        (proven_mem_view_t){ .ptr = mc2, .size = sizeof(mc2) })));
    ASSERT_TRUE(disp.head_count == 2u);
    ASSERT_TRUE(disp.max_heads == 4u);
    ASSERT_TRUE(disp.heads_generation == gen0 + 1u);

    uint32_t sid = 99u;
    rs_spice_rect_t r = { 0 };
    ASSERT_TRUE(rs_display_get_head_rect(&disp, 0u, &sid, &r));
    ASSERT_TRUE(sid == 0u && r.left == 0 && r.top == 0 && r.right == 1920 && r.bottom == 1080);
    ASSERT_TRUE(rs_display_get_head_rect(&disp, 1u, &sid, &r));
    ASSERT_TRUE(sid == 0u && r.left == 1920 && r.top == 0 && r.right == 3200 && r.bottom == 720);
    ASSERT_TRUE(!rs_display_get_head_rect(&disp, 2u, &sid, &r));

    /* 4-head with disabled head 1 (0x0) */
    uint8_t mc4[4u + 4u * 28u];
    rs_put_u16_le(mc4 + 0u, 4u);
    rs_put_u16_le(mc4 + 2u, 4u);
    put_head_wire(mc4 + 4u + 0u * 28u, 0u, 0u, 1024u, 768u, 0u,    0u, 0u);
    put_head_wire(mc4 + 4u + 1u * 28u, 1u, 0u, 0u,    0u,   0u,    0u, 0u);
    put_head_wire(mc4 + 4u + 2u * 28u, 2u, 0u, 800u,  600u, 1024u, 0u, 0u);
    put_head_wire(mc4 + 4u + 3u * 28u, 3u, 0u, 640u,  480u, 1824u, 0u, 0u);
    ASSERT_TRUE(proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG,
        (proven_mem_view_t){ .ptr = mc4, .size = sizeof(mc4) })));
    ASSERT_TRUE(disp.head_count == 4u);
    ASSERT_TRUE(rs_display_get_head_rect(&disp, 0u, &sid, &r));
    ASSERT_TRUE(!rs_display_get_head_rect(&disp, 1u, &sid, &r));
    ASSERT_TRUE(rs_display_get_head_rect(&disp, 2u, &sid, &r));
    ASSERT_TRUE(r.left == 1024 && r.right == 1824 && r.bottom == 600);
    ASSERT_TRUE(rs_display_get_head_rect(&disp, 3u, &sid, &r));
    ASSERT_TRUE(r.left == 1824 && r.right == 2464 && r.bottom == 480);

    /* Truncated MONITORS_CONFIG rejected */
    ASSERT_TRUE(!proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG,
        (proven_mem_view_t){ .ptr = mc2, .size = sizeof(mc2) - 1u })));

    /* DISPLAY_RESET clears heads */
    ASSERT_TRUE(proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_RESET,
        (proven_mem_view_t){ .ptr = nullptr, .size = 0u })));
    ASSERT_TRUE(disp.head_count == 0u);
    ASSERT_TRUE(!rs_display_get_head_rect(&disp, 0u, &sid, &r));

    rs_display_destroy(&disp);
    return 0;
}

static int sec_monitors(rs_display_state_t *disp, uint32_t w, uint32_t h, uint32_t sid) {
    uint8_t mc[4u + 28u];
    rs_put_u16_le(mc + 0u, 1u);
    rs_put_u16_le(mc + 2u, 1u);
    put_head_wire(mc + 4u, 0u, sid, w, h, 0u, 0u, 0u);
    return proven_is_ok(rs_display_handle_msg(
        disp, RS_SPICE_MSG_DISPLAY_MONITORS_CONFIG,
        (proven_mem_view_t){ .ptr = mc, .size = sizeof(mc) })) ? 0 : 1;
}

static int sec_surface(rs_display_state_t *disp, uint32_t w, uint32_t h) {
    uint8_t sc[20];
    rs_put_u32_le(sc + 0u, 0u);
    rs_put_u32_le(sc + 4u, w);
    rs_put_u32_le(sc + 8u, h);
    rs_put_u32_le(sc + 12u, RS_SPICE_SURFACE_FMT_32_xRGB);
    rs_put_u32_le(sc + 16u, RS_SPICE_SURFACE_FLAG_PRIMARY);
    return proven_is_ok(rs_display_handle_msg(
        disp, RS_SPICE_MSG_DISPLAY_SURFACE_CREATE,
        (proven_mem_view_t){ .ptr = sc, .size = sizeof(sc) })) ? 0 : 1;
}

/* The guest display going to sleep and back, and a mode change in flight: what the viewer may show. */
static int test_display_head_state(void) {
    rs_display_state_t disp;
    rs_display_init(&disp, proven_heap_allocator(), RS_DISPLAY_DEFAULT_QUOTA);
    ASSERT_TRUE(rs_display_head_state(nullptr, 0u) == RS_HEAD_NO_SURFACE);
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_NO_SURFACE);
    ASSERT_TRUE(sec_monitors(&disp, 1024u, 768u, 0u) == 0);           /* heads before any surface */
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_NO_SURFACE);
    ASSERT_TRUE(sec_surface(&disp, 1024u, 768u) == 0);
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_SHOWN);
    ASSERT_TRUE(rs_display_head_state(&disp, 1u) == RS_HEAD_OFF);
    ASSERT_TRUE(sec_monitors(&disp, 0u, 0u, 0u) == 0);                 /* the guest display sleeps */
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_OFF);
    ASSERT_TRUE(sec_monitors(&disp, 1024u, 768u, 0u) == 0);           /* and wakes */
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_SHOWN);
    ASSERT_TRUE(sec_monitors(&disp, 1920u, 1080u, 0u) == 0);          /* new mode before the new surface */
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_CHANGING);
    ASSERT_TRUE(sec_surface(&disp, 1920u, 1080u) == 0);
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_SHOWN);
    ASSERT_TRUE(sec_monitors(&disp, 1920u, 1080u, 7u) == 0);          /* a surface that does not exist */
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_CHANGING);
    ASSERT_TRUE(proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_RESET, (proven_mem_view_t){ .ptr = nullptr, .size = 0u })));
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_NO_SURFACE);
    ASSERT_TRUE(sec_surface(&disp, 800u, 600u) == 0);                  /* no MONITORS_CONFIG at all */
    ASSERT_TRUE(rs_display_head_state(&disp, 0u) == RS_HEAD_SHOWN);
    ASSERT_TRUE(rs_display_head_state(&disp, 1u) == RS_HEAD_OFF);
    /* SHOWN exactly when get_head_rect succeeds, for every head count and size */
    for (uint32_t w = 0u; w <= 900u; w += 300u) {
        ASSERT_TRUE(sec_monitors(&disp, w, 600u, 0u) == 0);
        for (uint32_t i = 0u; i < 3u; ++i) {
            rs_spice_rect_t r;
            ASSERT_TRUE((rs_display_head_state(&disp, i) == RS_HEAD_SHOWN) ==
                        rs_display_get_head_rect(&disp, i, nullptr, &r));
        }
    }
    rs_display_destroy(&disp);
    return 0;
}

static int sec_fill(rs_display_state_t *disp) {
    uint8_t fm[20 + 1 + 1 + 4 + 2 + 13];
    memset(fm, 0, sizeof(fm));
    rs_put_u32_le(fm + 0u, 0u);
    rs_put_u32_le(fm + 4u, 0u);  rs_put_u32_le(fm + 8u, 0u);   /* top, left */
    rs_put_u32_le(fm + 12u, 2u); rs_put_u32_le(fm + 16u, 2u);  /* bottom, right */
    fm[20] = RS_SPICE_CLIP_NONE;
    fm[21] = RS_SPICE_BRUSH_SOLID;
    rs_put_u32_le(fm + 22u, 0x00112233u);
    rs_put_u16_le(fm + 26u, RS_SPICE_ROPD_OP_PUT);
    return proven_is_ok(rs_display_handle_msg(
        disp, RS_SPICE_MSG_DISPLAY_DRAW_FILL,
        (proven_mem_view_t){ .ptr = fm, .size = sizeof(fm) })) ? 0 : 1;
}

/* The guest makes its screen again (after its display slept) and draws nothing yet: blank, not "shown". */
static int test_display_primary_blank(void) {
    rs_display_state_t disp;
    rs_display_init(&disp, proven_heap_allocator(), RS_DISPLAY_DEFAULT_QUOTA);
    ASSERT_TRUE(!rs_display_primary_blank(nullptr));
    ASSERT_TRUE(!rs_display_primary_blank(&disp));
    ASSERT_TRUE(sec_surface(&disp, 64u, 48u) == 0);
    ASSERT_TRUE(!rs_display_primary_blank(&disp));                     /* first screen: still connecting */
    ASSERT_TRUE(sec_fill(&disp) == 0);
    ASSERT_TRUE(!rs_display_primary_blank(&disp));
    ASSERT_TRUE(sec_surface(&disp, 64u, 48u) == 0);                    /* same size, made again */
    ASSERT_TRUE(!rs_display_primary_blank(&disp) && disp.primary_kept && disp.primary_keeps == 1u);
    const rs_surface_t *p = rs_display_primary(&disp);
    ASSERT_TRUE(p != nullptr && rs_get_u32_le(p->pixels + (1u * 64u + 1u) * 4u) == 0xff112233u);  /* last picture */
    ASSERT_TRUE(disp.kept_pixels == nullptr);
    ASSERT_TRUE(sec_surface(&disp, 80u, 60u) == 0);                    /* another size: starts black */
    ASSERT_TRUE(!disp.primary_kept && disp.primary_keeps == 1u && disp.kept_pixels == nullptr);
    ASSERT_TRUE(rs_display_primary_blank(&disp));
    ASSERT_TRUE(sec_monitors(&disp, 80u, 60u, 0u) == 0);               /* monitors config is not a draw */
    ASSERT_TRUE(rs_display_primary_blank(&disp));
    ASSERT_TRUE(sec_fill(&disp) == 0);                                 /* the guest draws again */
    ASSERT_TRUE(!rs_display_primary_blank(&disp));
    uint8_t sid[4];
    rs_put_u32_le(sid, 0u);
    ASSERT_TRUE(proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_SURFACE_DESTROY, (proven_mem_view_t){ .ptr = sid, .size = 4u })));
    ASSERT_TRUE(!rs_display_primary_blank(&disp) && disp.kept_pixels != nullptr);   /* no surface; picture kept */
    ASSERT_TRUE(sec_surface(&disp, 100u, 60u) == 0);
    ASSERT_TRUE(rs_display_primary_blank(&disp) && disp.kept_pixels == nullptr);
    ASSERT_TRUE(proven_is_ok(rs_display_handle_msg(
        &disp, RS_SPICE_MSG_DISPLAY_MARK, (proven_mem_view_t){ .ptr = nullptr, .size = 0u })));
    ASSERT_TRUE(!rs_display_primary_blank(&disp));                     /* the server says it is ready */
    rs_display_destroy(&disp);
    return 0;
}

int test_multimon_run_all(void) {
    if (test_display_primary_blank() != 0) return 1;
    if (test_display_head_state() != 0) return 1;
    if (test_vdagent_monitors_multi() != 0) return 1;
    if (test_display_monitors_config() != 0) return 1;
    return 0;
}
