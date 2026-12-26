/* SPDX-License-Identifier: MIT */
#include "rs_win_name.h"

#include <string.h>

bool rs_win_name_is_device(const char *name, size_t len) {
    if (name == nullptr) return false;
    size_t stem = 0u;
    while (stem < len && name[stem] != '.') ++stem;
    while (stem > 0u && name[stem - 1u] == ' ') --stem;
    if (stem < 3u || stem > 5u) return false;

    char up[3];
    for (size_t i = 0u; i < 3u; ++i) {
        up[i] = (name[i] >= 'a' && name[i] <= 'z') ? (char)(name[i] - ('a' - 'A')) : name[i];
    }
    if (stem == 3u) {
        return memcmp(up, "CON", 3u) == 0 || memcmp(up, "PRN", 3u) == 0 ||
               memcmp(up, "AUX", 3u) == 0 || memcmp(up, "NUL", 3u) == 0;
    }
    if (memcmp(up, "COM", 3u) != 0 && memcmp(up, "LPT", 3u) != 0) return false;
    if (stem == 4u) return name[3] >= '0' && name[3] <= '9';
    unsigned char last = (unsigned char)name[4];   /* U+00B9, U+00B2, U+00B3 */
    return (unsigned char)name[3] == 0xc2u && (last == 0xb9u || last == 0xb2u || last == 0xb3u);
}
