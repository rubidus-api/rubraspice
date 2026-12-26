/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_CLI_FILE_H
#define RUBRASPICE_CLI_FILE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *ptr;
    size_t   size;
} rs_cli_buf_t;

/* The whole file, also of a pipe. False when it cannot be read to its end or is over `max`. */
[[nodiscard]] bool rs_cli_read_file(const char *path, size_t max, rs_cli_buf_t *out);
void rs_cli_free(rs_cli_buf_t *m);

#endif /* RUBRASPICE_CLI_FILE_H */
