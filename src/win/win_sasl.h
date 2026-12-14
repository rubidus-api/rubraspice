/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_SASL_H
#define RUBRASPICE_WIN_SASL_H

#ifdef _WIN32

#include "rs_sasl.h"

#include <stdbool.h>

/**
 * @brief Dynamically probe secur32.dll and the SSPI Kerberos security package.
 */
bool rs_win_sasl_probe_kerberos(void);

/**
 * @brief Windows SASL provider supporting SSPI Kerberos (GSSAPI) with fallback to PLAIN over TLS.
 */
const rs_sasl_provider_t *rs_win_sasl_provider(void);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_SASL_H */
