/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_NAME_H
#define RUBRASPICE_WIN_NAME_H

#include <stdbool.h>
#include <stddef.h>

/* True for a file name (UTF-8, one path segment) that Windows takes for a device: CON, PRN, AUX,
 * NUL, COM0-9, LPT0-9 and COM/LPT with a superscript 1-3, in any case, with any extension and with
 * spaces before it. */
[[nodiscard]] bool rs_win_name_is_device(const char *name, size_t len);

#endif /* RUBRASPICE_WIN_NAME_H */
