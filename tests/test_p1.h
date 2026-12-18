/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_TEST_P1_H
#define RUBRASPICE_TEST_P1_H

int test_p1_run_all(void);
int test_p1_run_live(void);

#include <stddef.h>
#include <stdint.h>

/* A 202-byte SpiceLinkReply with the test RSA key (mock servers; also tests/test_tunnel.c). */
size_t build_link_reply(uint8_t *out, size_t cap, uint32_t err_code, uint32_t common_caps, uint32_t channel_caps);

#endif /* RUBRASPICE_TEST_P1_H */
