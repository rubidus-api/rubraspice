/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WEBDAV_H
#define RUBRASPICE_WEBDAV_H

#include "proven/allocator.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_WEBDAV_MUX_HDR_BYTES   = 10u,
    RS_WEBDAV_MUX_MAX_PAYLOAD = 65535u,
    RS_WEBDAV_TX_CHUNK        = 32768u,
    RS_WEBDAV_MAX_CLIENTS     = 8u,
    RS_WEBDAV_CLIENT_SLOTS    = 40u,       /* with the answered ones whose body still comes */
    RS_WEBDAV_REFUSED_IDS     = 64u,
    RS_WEBDAV_HDR_MAX         = 16384u,
    RS_WEBDAV_IO_CHUNK        = 16384u,
    RS_WEBDAV_LIST_CAP        = 4096u,     /* the first try; doubled up to RS_WEBDAV_LIST_MAX */
    RS_WEBDAV_LIST_MAX        = 65536u,
    RS_WEBDAV_MAX_PUT_BYTES   = (2u * 1024u * 1024u * 1024u - 1u),
};

[[nodiscard]] proven_err_t rs_spice_port_parse_init(
    proven_mem_view_t body,
    char *out_name,
    size_t name_cap,
    bool *out_opened);

typedef proven_err_t (*rs_webdav_demux_cb_t)(
    void *ctx,
    int64_t client_id,
    proven_mem_view_t payload);

typedef struct {
    proven_allocator_t alloc;
    uint8_t            hdr[RS_WEBDAV_MUX_HDR_BYTES];
    size_t             hdr_have;
    int64_t            cur_client_id;
    uint16_t           expected_size;
    uint8_t           *payload;
    size_t             payload_have;
} rs_webdav_demux_t;

void rs_webdav_demux_init(rs_webdav_demux_t *d, proven_allocator_t alloc);
void rs_webdav_demux_reset(rs_webdav_demux_t *d);
void rs_webdav_demux_destroy(rs_webdav_demux_t *d);

[[nodiscard]] proven_err_t rs_webdav_demux_feed(
    rs_webdav_demux_t *d,
    proven_mem_view_t chunk,
    rs_webdav_demux_cb_t cb,
    void *cb_ctx);

[[nodiscard]] proven_err_t rs_webdav_mux_encode_frame(
    int64_t client_id,
    proven_mem_view_t payload,
    uint8_t *out,
    size_t cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_webdav_normalize_path(
    const char *uri_path,
    char *out_rel,
    size_t out_cap);

[[nodiscard]] proven_err_t rs_webdav_extract_dest_path(
    const char *dest_header,
    char *out_rel,
    size_t out_cap);

[[nodiscard]] proven_err_t rs_webdav_xml_escape(
    const char *src,
    char *out,
    size_t out_cap,
    size_t *out_len);

[[nodiscard]] proven_err_t rs_webdav_uri_encode_path(
    const char *rel_path,
    bool is_dir,
    char *out,
    size_t out_cap,
    size_t *out_len);

typedef struct {
    char     name[260];
    bool     is_dir;
    uint64_t size;
    int64_t  mtime_unix;
} rs_webdav_entry_t;

typedef struct {
    void *ctx;
    proven_err_t (*stat)(void *ctx, const char *rel_path, rs_webdav_entry_t *out);
    /* PROVEN_ERR_OUT_OF_BOUNDS when the folder has more than `cap` entries: never a short list. */
    proven_err_t (*list_dir)(void *ctx, const char *rel_path, rs_webdav_entry_t *out, size_t cap, size_t *out_count);
    proven_err_t (*get_open)(void *ctx, const char *rel_path, void **out_handle, rs_webdav_entry_t *out_stat);
    proven_err_t (*get_read)(void *ctx, void *handle, uint64_t offset, uint8_t *buf, size_t want, size_t *out_read);
    void         (*get_close)(void *ctx, void *handle);
    proven_err_t (*put_open)(void *ctx, const char *rel_path, void **out_handle, bool *out_existed);
    proven_err_t (*put_write)(void *ctx, void *handle, const uint8_t *data, size_t len);
    proven_err_t (*put_close)(void *ctx, void *handle, bool commit);
    proven_err_t (*mkdir)(void *ctx, const char *rel_path);
    proven_err_t (*remove)(void *ctx, const char *rel_path);
    proven_err_t (*move)(void *ctx, const char *src_rel, const char *dst_rel, bool overwrite);
    proven_err_t (*copy)(void *ctx, const char *src_rel, const char *dst_rel, bool overwrite);
} rs_webdav_fs_t;

typedef proven_err_t (*rs_webdav_tx_cb_t)(void *ctx, proven_mem_view_t mux_frame);

typedef struct {
    bool     active;
    int64_t  client_id;
    uint8_t *hdr_buf;
    size_t   hdr_len;
    bool     is_head;
    bool     answered;    /* the response went out: the rest of the body is dropped, never read as a request */
    uint64_t body_left;   /* body bytes still to come; UINT64_MAX: unknown, until the guest closes */
    bool     in_put;
    bool     put_existed;
    bool     put_chunked;
    uint8_t  chunk_state; /* 0=size line, 1=data, 2=post-data CRLF, 3=trailers */
    uint64_t put_remaining;
    uint64_t put_written;
    void    *put_handle;
    char     line_buf[64];
    size_t   line_len;
    size_t   trailer_line_len;
    size_t   trailer_total;
    bool     trailer_prev_cr;
} rs_webdav_client_t;

typedef struct {
    proven_allocator_t alloc;
    rs_webdav_fs_t     fs;
    bool               readonly;
    rs_webdav_tx_cb_t  tx_cb;
    void              *tx_ctx;
    uint64_t           lock_seq;
    uint64_t           req_count;
    uint8_t           *tx_buf;
    uint8_t           *io_buf;
    rs_webdav_client_t clients[RS_WEBDAV_CLIENT_SLOTS];
    /* Refused while every slot was taken: the rest they send is not a request. The oldest is
     * forgotten first. */
    struct { bool used; int64_t id; } refused[RS_WEBDAV_REFUSED_IDS];
    uint32_t           refused_next;
} rs_webdav_server_t;

void rs_webdav_server_init(
    rs_webdav_server_t *srv,
    proven_allocator_t alloc,
    const rs_webdav_fs_t *fs,
    bool readonly,
    rs_webdav_tx_cb_t tx_cb,
    void *tx_ctx);

void rs_webdav_server_close_all(rs_webdav_server_t *srv);
void rs_webdav_server_destroy(rs_webdav_server_t *srv);

[[nodiscard]] proven_err_t rs_webdav_server_on_frame(
    rs_webdav_server_t *srv,
    int64_t client_id,
    proven_mem_view_t payload);

/* State of the shared folder as the user sees it. `connected` and
 * `active_readonly` describe the channel opened at connect time; the cfg_*
 * values are the current Settings, which only apply on the next connection. */
typedef enum rs_share_state {
    RS_SHARE_OFF = 0,      /* not connected, and Settings have it off or no folder */
    RS_SHARE_WAITING,      /* not connected, but Settings have it on with a folder */
    RS_SHARE_ACTIVE_RO,    /* connected, guest can only read */
    RS_SHARE_ACTIVE_RW,    /* connected, guest can read and write */
} rs_share_state_t;

rs_share_state_t rs_share_state(
    bool cfg_enabled,
    const char *cfg_dir,
    bool connected,
    bool active_readonly);

/* True when the share is connected but Settings now differ from what the
 * channel was opened with, so a reconnect is needed to apply them. */
bool rs_share_reconnect_pending(
    bool connected,
    const char *active_dir,
    bool active_readonly,
    bool cfg_enabled,
    const char *cfg_dir,
    bool cfg_readonly);

#endif /* RUBRASPICE_WEBDAV_H */
