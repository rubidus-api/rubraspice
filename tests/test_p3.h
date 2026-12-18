/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_TEST_P3_H
#define RUBRASPICE_TEST_P3_H

#include <stdint.h>

int test_p3_run_all(void);
#include "rs_tunnel.h"

int test_p3_run_live_soak(uint32_t duration_sec);
void test_p3_live_set_tunnel(rs_tunnel_t *t);   /* nullptr: direct */

#endif /* RUBRASPICE_TEST_P3_H */
