/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_GUEST_HELP_H
#define RUBRASPICE_WIN_GUEST_HELP_H

#ifdef _WIN32

#include "win_session.h"
#include "rs_settings.h"

/* Guest Setup window: live status of the guest-side pieces (vdagent, WebDAV,
 * audio) plus how to install them. `settings` must outlive the window. */
void rs_win_guest_help_show(
    HINSTANCE hinst,
    HWND owner,
    rs_win_session_t *sess,
    const rs_global_settings_t *settings);

/* Forget the session (it is going away) and close the window. */
void rs_win_guest_help_close(void);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_GUEST_HELP_H */
