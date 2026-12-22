/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_SETTINGS_H
#define RUBRASPICE_SETTINGS_H

#include "rs_profiles.h"
#include "rs_spice_proto.h"

#include "proven/allocator.h"
#include "proven/types.h"
#include "proven/u8str.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_FORCED_W_MIN = 320u,
    RS_FORCED_W_MAX = 7680u,
    RS_FORCED_H_MIN = 200u,
    RS_FORCED_H_MAX = 4320u,
};

typedef enum {
    RS_SCALE_FIT = 0,
    RS_SCALE_ONE_TO_ONE = 1,
    RS_SCALE_STRETCH = 2,
    RS_SCALE_INTEGER = 3,
    RS_SCALE_AUTO_RESIZE = 4,
    RS_SCALE_MODE_COUNT = 5,
} rs_scale_mode_t;

typedef enum {
    RS_CLIP_BIDIRECTIONAL = 0,
    RS_CLIP_HOST_TO_GUEST = 1,
    RS_CLIP_GUEST_TO_HOST = 2,
    RS_CLIP_OFF = 3,
    RS_CLIP_MODE_COUNT = 4,
} rs_clipboard_mode_t;

typedef enum {
    RS_DL_POLICY_OFF = 0,
    RS_DL_POLICY_ASK = 1,
    RS_DL_POLICY_AUTO = 2,
    RS_DL_POLICY_COUNT = 3,
} rs_download_policy_t;

typedef enum {
    RS_HIDPI_SYNC_LOGICAL      = 0, /* Auto-Resize sends logical DIPs; 1:1 & cursor scale by host DPI */
    RS_HIDPI_SYNC_GUEST_NATIVE = 1, /* Auto-Resize sends physical px; 1:1 & cursor stay 1:1 physical */
    RS_HIDPI_SYNC_CLIENT_ONLY  = 2, /* Host UI scales; guest/viewport/cursor stay raw physical px & ignore DPI resize */
    RS_HIDPI_SYNC_COUNT        = 3,
} rs_hidpi_sync_t;

typedef enum {
    RS_RENDERER_AUTO  = 0, /* Try D3D11/DXGI (Hardware -> WARP), fallback to GDI */
    RS_RENDERER_D3D11 = 1, /* Prefer D3D11/DXGI (fallback GDI only if unavailable) */
    RS_RENDERER_GDI   = 2, /* Force Win32 GDI StretchDIBits */
    RS_RENDERER_COUNT = 3,
} rs_renderer_mode_t;

/* The edge the toolbar handle sits on (R3.9); the bar opens along the same edge. */
typedef enum {
    RS_TB_EDGE_TOP = 0,
    RS_TB_EDGE_RIGHT,
    RS_TB_EDGE_BOTTOM,
    RS_TB_EDGE_LEFT,
    RS_TB_EDGE_COUNT
} rs_tb_edge_t;

enum { RS_TB_HANDLE_POS_MAX = 1000u };   /* the handle's place along its edge, in per mille */

typedef struct {
    bool                         default_tls;
    rs_spice_image_compression_t preferred_compression;
    bool                         toolbar_pinned;
    bool                         toolbar_handle;      /* the movable box that opens the unpinned toolbar */
    bool                         keep_aspect;         /* resizing the viewer keeps the guest aspect ratio */
    bool                         monitors_one_window; /* guest monitors: one window that switches (Res.), not one window each */
    rs_tb_edge_t                 toolbar_handle_edge;
    uint32_t                     toolbar_handle_pos;  /* 0..RS_TB_HANDLE_POS_MAX along the edge */
    rs_scale_mode_t              scale_mode;
    bool                         auto_capture_fullscreen;
    bool                         capture_on_connect;
    rs_clipboard_mode_t          clipboard_mode;
    bool                         file_xfer_enabled;
    rs_download_policy_t         download_policy;
    char                         download_dir[RS_PROFILE_CA_CAP];
    bool                         force_resolution;
    uint32_t                     forced_width;
    uint32_t                     forced_height;
    rs_hidpi_sync_t              hidpi_sync;
    rs_renderer_mode_t           renderer;
    bool                         audio_playback_enabled;
    bool                         audio_record_enabled;
    bool                         webdav_enabled;
    bool                         webdav_readonly;
    char                         webdav_share_dir[RS_PROFILE_CA_CAP];
    bool                         smartcard_enabled;
    bool                         log_auto_open_on_error;
    bool                         log_verbose;
} rs_global_settings_t;

void rs_settings_defaults(rs_global_settings_t *s);
/* "top", "right", "bottom", "left": the toolbar_handle_edge value in rubraspice.ini. */
const char *rs_tb_edge_name(rs_tb_edge_t e);
void rs_settings_normalize(rs_global_settings_t *s);

const char *rs_scale_mode_name(rs_scale_mode_t mode);
rs_scale_mode_t rs_scale_mode_parse(proven_u8str_view_t v);

const char *rs_clipboard_mode_name(rs_clipboard_mode_t mode);
rs_clipboard_mode_t rs_clipboard_mode_parse(proven_u8str_view_t v);

const char *rs_download_policy_name(rs_download_policy_t pol);
rs_download_policy_t rs_download_policy_parse(proven_u8str_view_t v);

const char *rs_compression_name(rs_spice_image_compression_t comp);
rs_spice_image_compression_t rs_compression_parse(proven_u8str_view_t v);

const char *rs_hidpi_sync_name(rs_hidpi_sync_t mode);
rs_hidpi_sync_t rs_hidpi_sync_parse(proven_u8str_view_t v);

const char *rs_renderer_mode_name(rs_renderer_mode_t mode);
rs_renderer_mode_t rs_renderer_mode_parse(proven_u8str_view_t v);

proven_err_t rs_config_parse(
    rs_profile_list_t *profiles,
    rs_global_settings_t *settings,
    proven_u8str_view_t text);

proven_err_t rs_config_format(
    const rs_profile_list_t *profiles,
    const rs_global_settings_t *settings,
    proven_allocator_t alloc,
    proven_u8str_t *out);

/* Profile sections of a config file that this version cannot read (plan ini-lines, R3.14): they
 * stay in the file as they are; this list only names them so the app can show and remove them. */
enum { RS_CONFIG_KEEP_MAX = 96u };

typedef struct {
    char   name[RS_PROFILE_NAME_CAP];  /* may be cut */
    bool   name_cut;                   /* the section's name did not fit (or was empty) */
    size_t section;                    /* index of its header among the file's section headers */
    bool   dropped;                    /* the user removed it: the next save leaves it out */
} rs_config_kept_t;

typedef struct {
    rs_config_kept_t items[RS_CONFIG_KEEP_MAX];
    size_t           count;
    size_t           unlisted;         /* unreadable sections past RS_CONFIG_KEEP_MAX: kept, not listed */
} rs_config_keep_t;

void rs_config_keep_init(rs_config_keep_t *keep);
void rs_config_keep_clear(rs_config_keep_t *keep, proven_allocator_t alloc);
size_t rs_config_keep_sections(const rs_config_keep_t *keep);              /* not dropped */
const rs_config_kept_t *rs_config_keep_section_at(const rs_config_keep_t *keep, size_t i);
bool rs_config_keep_has_section(const rs_config_keep_t *keep, proven_u8str_view_t name);
void rs_config_keep_drop_section(rs_config_keep_t *keep, proven_allocator_t alloc, size_t i);

/* Like rs_config_parse, but a profile section that does not load (or the 33rd profile) is left
 * out and named in `keep`, and lines this version does not know are skipped; `keep` must be empty
 * (init or clear). Fails only for text that is not text (a NUL byte) or memory; then nothing is
 * changed and `keep` stays empty. */
proven_err_t rs_config_parse_keep(
    rs_profile_list_t *profiles,
    rs_global_settings_t *settings,
    rs_config_keep_t *keep,
    proven_allocator_t alloc,
    proven_u8str_view_t text);

/* The file `original` (as loaded) with the values of `profiles` and `settings` written into it:
 * every line stays byte for byte except a line whose value changed since `original` (its value
 * is replaced), a key that went away (its lines go), a profile that was deleted (its sections go),
 * and a section `keep` marks dropped (it goes). Lines with keys this version does not own, secret-
 * looking ones (`password` and the like) included, are never touched. A new key goes after the last key line of its section, a new profile at the end, in the
 * file's own line ending ("\n" for an empty file). When the order of `profiles` changed, their
 * sections trade places whole, each with the comment lines right above its header. `keep` may be nullptr. For a file that does
 * not exist yet, write rs_config_format instead (every setting listed, for hand editing). */
proven_err_t rs_config_update(
    proven_u8str_view_t original,
    const rs_profile_list_t *profiles,
    const rs_global_settings_t *settings,
    const rs_config_keep_t *keep,
    proven_allocator_t alloc,
    proven_u8str_t *out);

#endif /* RUBRASPICE_SETTINGS_H */
