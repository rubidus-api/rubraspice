/* SPDX-License-Identifier: MIT */
#include "rs_cli_file.h"

#include <stdio.h>
#include <stdlib.h>

bool rs_cli_read_file(const char *path, size_t max, rs_cli_buf_t *out) {
    *out = (rs_cli_buf_t){ 0 };
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return false;
    size_t cap = 0u;
    bool ok = true;
    while (ok && feof(f) == 0) {
        if (out->size == cap) {
            size_t ncap = cap == 0u ? 65536u : cap * 2u;
            uint8_t *np = cap <= max ? realloc(out->ptr, ncap) : nullptr;
            if (np == nullptr) { ok = false; break; }
            out->ptr = np;
            cap = ncap;
        }
        out->size += fread(out->ptr + out->size, 1u, cap - out->size, f);
        ok = ferror(f) == 0 && out->size <= max;
    }
    fclose(f);
    if (!ok) {
        free(out->ptr);
        *out = (rs_cli_buf_t){ 0 };
    }
    return ok;
}

void rs_cli_free(rs_cli_buf_t *m) {
    free(m->ptr);
    *m = (rs_cli_buf_t){ 0 };
}
