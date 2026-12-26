/* SPDX-License-Identifier: MIT */
#include "rs_webdav.h"

#include "proven/u8str.h"
#include "rs_win_name.h"
#include "rs_wire.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int rs_ascii_hex_val(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

static bool rs_ascii_ci_eq(const char *a, const char *b) {
    if (a == nullptr || b == nullptr) return false;
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static bool rs_ascii_ci_eq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0u; i < n; ++i) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

proven_err_t rs_spice_port_parse_init(
    proven_mem_view_t body,
    char *out_name,
    size_t name_cap,
    bool *out_opened) {
    if (out_name == nullptr || name_cap == 0u || out_opened == nullptr) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_name = '\0';
    *out_opened = false;
    if (body.ptr == nullptr || body.size < 9u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    uint32_t name_size = rs_get_u32_le(body.ptr + 0u);
    uint32_t offset = rs_get_u32_le(body.ptr + 4u);
    uint8_t opened = body.ptr[8u];
    *out_opened = (opened != 0u);

    if (name_size == 0u) return PROVEN_OK;
    if (offset < 9u || (size_t)offset > body.size || (size_t)name_size > body.size - (size_t)offset) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    const uint8_t *src = body.ptr + (size_t)offset;
    size_t copy_n = (size_t)name_size;
    while (copy_n > 0u && src[copy_n - 1u] == 0u) {
        --copy_n;
    }
    if (copy_n >= name_cap) copy_n = name_cap - 1u;
    if (copy_n > 0u) memcpy(out_name, src, copy_n);
    out_name[copy_n] = '\0';
    return PROVEN_OK;
}

void rs_webdav_demux_init(rs_webdav_demux_t *d, proven_allocator_t alloc) {
    if (d == nullptr) return;
    memset(d, 0, sizeof(*d));
    d->alloc = alloc;
}

void rs_webdav_demux_reset(rs_webdav_demux_t *d) {
    if (d == nullptr) return;
    d->hdr_have = 0u;
    d->cur_client_id = 0;
    d->expected_size = 0u;
    d->payload_have = 0u;
}

void rs_webdav_demux_destroy(rs_webdav_demux_t *d) {
    if (d == nullptr) return;
    if (d->payload != nullptr && d->alloc.free_fn != nullptr) {
        d->alloc.free_fn(d->alloc.ctx, d->payload);
    }
    memset(d, 0, sizeof(*d));
}

proven_err_t rs_webdav_demux_feed(
    rs_webdav_demux_t *d,
    proven_mem_view_t chunk,
    rs_webdav_demux_cb_t cb,
    void *cb_ctx) {
    if (d == nullptr || cb == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (chunk.size > 0u && chunk.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    if (d->payload == nullptr) {
        if (d->alloc.alloc_fn == nullptr) return PROVEN_ERR_INVALID_ARG;
        proven_result_mem_mut_t mem = d->alloc.alloc_fn(
            d->alloc.ctx, RS_WEBDAV_MUX_MAX_PAYLOAD, 16u);
        if (!proven_is_ok(mem.err)) return mem.err;
        d->payload = mem.value.ptr;
    }

    size_t pos = 0u;
    while (pos < chunk.size) {
        if (d->hdr_have < RS_WEBDAV_MUX_HDR_BYTES) {
            size_t need = RS_WEBDAV_MUX_HDR_BYTES - d->hdr_have;
            size_t avail = chunk.size - pos;
            size_t take = (avail < need) ? avail : need;
            memcpy(d->hdr + d->hdr_have, chunk.ptr + pos, take);
            d->hdr_have += take;
            pos += take;
            if (d->hdr_have < RS_WEBDAV_MUX_HDR_BYTES) break;

            uint64_t cid_u = rs_get_u64_le(d->hdr + 0u);
            memcpy(&d->cur_client_id, &cid_u, sizeof(cid_u));
            d->expected_size = rs_get_u16_le(d->hdr + 8u);
            d->payload_have = 0u;

            if (d->expected_size == 0u) {
                proven_err_t cerr = cb(
                    cb_ctx, d->cur_client_id,
                    (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
                d->hdr_have = 0u;
                d->cur_client_id = 0;
                if (!proven_is_ok(cerr)) return cerr;
                continue;
            }
        }

        size_t need = (size_t)d->expected_size - d->payload_have;
        size_t avail = chunk.size - pos;
        size_t take = (avail < need) ? avail : need;
        if (take > 0u) {
            memcpy(d->payload + d->payload_have, chunk.ptr + pos, take);
            d->payload_have += take;
            pos += take;
        }
        if (d->payload_have == (size_t)d->expected_size) {
            proven_err_t cerr = cb(
                cb_ctx, d->cur_client_id,
                (proven_mem_view_t){ .ptr = d->payload, .size = d->expected_size });
            d->hdr_have = 0u;
            d->cur_client_id = 0;
            d->expected_size = 0u;
            d->payload_have = 0u;
            if (!proven_is_ok(cerr)) return cerr;
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_webdav_mux_encode_frame(
    int64_t client_id,
    proven_mem_view_t payload,
    uint8_t *out,
    size_t cap,
    size_t *out_len) {
    if (out == nullptr || out_len == nullptr) return PROVEN_ERR_INVALID_ARG;
    if (payload.size > RS_WEBDAV_MUX_MAX_PAYLOAD) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (payload.size > 0u && payload.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;
    size_t need = RS_WEBDAV_MUX_HDR_BYTES + payload.size;
    if (cap < need) return PROVEN_ERR_OUT_OF_BOUNDS;

    uint64_t cid_u = 0u;
    memcpy(&cid_u, &client_id, sizeof(cid_u));
    rs_put_u64_le(out + 0u, cid_u);
    rs_put_u16_le(out + 8u, (uint16_t)payload.size);
    if (payload.size > 0u) {
        memcpy(out + RS_WEBDAV_MUX_HDR_BYTES, payload.ptr, payload.size);
    }
    *out_len = need;
    return PROVEN_OK;
}

proven_err_t rs_webdav_normalize_path(
    const char *uri_path,
    char *out_rel,
    size_t out_cap) {
    if (uri_path == nullptr || out_rel == nullptr || out_cap == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    *out_rel = '\0';

    size_t raw_len = 0u;
    while (uri_path[raw_len] != '\0' && uri_path[raw_len] != '?' && uri_path[raw_len] != '#') {
        if (uri_path[raw_len] == '\\') return PROVEN_ERR_PERMISSION;
        ++raw_len;
        if (raw_len > 2048u) return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    char decoded[2049];
    size_t dec_len = 0u;
    for (size_t i = 0u; i < raw_len; ++i) {
        unsigned char c = (unsigned char)uri_path[i];
        if (c == '%') {
            if (i + 2u >= raw_len) return PROVEN_ERR_INVALID_FORMAT;
            int hi = rs_ascii_hex_val(uri_path[i + 1u]);
            int lo = rs_ascii_hex_val(uri_path[i + 2u]);
            if (hi < 0 || lo < 0) return PROVEN_ERR_INVALID_FORMAT;
            c = (unsigned char)((hi << 4) | lo);
            i += 2u;
        }
        if (c < 0x20u || c == 0x7fu || c == '\\') {
            return PROVEN_ERR_PERMISSION;
        }
        decoded[dec_len++] = (char)c;
    }
    decoded[dec_len] = '\0';

    size_t out_len = 0u;
    size_t pos = 0u;
    while (pos < dec_len) {
        while (pos < dec_len && decoded[pos] == '/') ++pos;
        if (pos >= dec_len) break;
        size_t seg_start = pos;
        while (pos < dec_len && decoded[pos] != '/') ++pos;
        size_t seg_len = pos - seg_start;

        if (seg_len == 1u && decoded[seg_start] == '.') {
            continue;
        }
        if (seg_len == 2u && decoded[seg_start] == '.' && decoded[seg_start + 1u] == '.') {
            return PROVEN_ERR_PERMISSION;
        }

        for (size_t k = 0u; k < seg_len; ++k) {
            char sc = decoded[seg_start + k];
            if (sc == ':' || sc == '*' || sc == '?' || sc == '"' ||
                sc == '<' || sc == '>' || sc == '|') {
                return PROVEN_ERR_PERMISSION;
            }
        }
        char last = decoded[seg_start + seg_len - 1u];
        if (last == '.' || last == ' ') {
            return PROVEN_ERR_PERMISSION;
        }
        if (rs_win_name_is_device(decoded + seg_start, seg_len)) {
            return PROVEN_ERR_PERMISSION;
        }

        size_t need = seg_len + (out_len > 0u ? 1u : 0u);
        if (out_len + need >= out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
        if (out_len > 0u) out_rel[out_len++] = '/';
        memcpy(out_rel + out_len, decoded + seg_start, seg_len);
        out_len += seg_len;
    }
    out_rel[out_len] = '\0';
    return PROVEN_OK;
}

proven_err_t rs_webdav_extract_dest_path(
    const char *dest_header,
    char *out_rel,
    size_t out_cap) {
    if (dest_header == nullptr || out_rel == nullptr || out_cap == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    const char *p = dest_header;
    while (*p == ' ' || *p == '\t') ++p;
    if (rs_ascii_ci_eq_n(p, "http://", 7u)) {
        p += 7u;
        while (*p != '\0' && *p != '/' && *p != '?' && *p != '#') ++p;
    } else if (rs_ascii_ci_eq_n(p, "https://", 8u)) {
        p += 8u;
        while (*p != '\0' && *p != '/' && *p != '?' && *p != '#') ++p;
    }
    if (*p == '\0') return rs_webdav_normalize_path("/", out_rel, out_cap);
    return rs_webdav_normalize_path(p, out_rel, out_cap);
}

proven_err_t rs_webdav_xml_escape(
    const char *src,
    char *out,
    size_t out_cap,
    size_t *out_len) {
    if (src == nullptr || out == nullptr || out_cap == 0u) return PROVEN_ERR_INVALID_ARG;
    size_t w = 0u;
    for (size_t i = 0u; src[i] != '\0'; ++i) {
        const char *rep = nullptr;
        size_t rlen = 0u;
        switch (src[i]) {
        case '&':  rep = "&amp;";  rlen = 5u; break;
        case '<':  rep = "&lt;";   rlen = 4u; break;
        case '>':  rep = "&gt;";   rlen = 4u; break;
        case '"':  rep = "&quot;"; rlen = 6u; break;
        case '\'': rep = "&apos;"; rlen = 6u; break;
        default: break;
        }
        if (rep != nullptr) {
            if (w + rlen >= out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
            memcpy(out + w, rep, rlen);
            w += rlen;
        } else {
            if (w + 1u >= out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
            out[w++] = src[i];
        }
    }
    out[w] = '\0';
    if (out_len != nullptr) *out_len = w;
    return PROVEN_OK;
}

static bool rs_uri_is_unreserved(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= 'a' && c <= 'z') return true;
    if (c >= '0' && c <= '9') return true;
    return c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
}

proven_err_t rs_webdav_uri_encode_path(
    const char *rel_path,
    bool is_dir,
    char *out,
    size_t out_cap,
    size_t *out_len) {
    if (rel_path == nullptr || out == nullptr || out_cap < 2u) return PROVEN_ERR_INVALID_ARG;
    static const char k_hex[] = "0123456789ABCDEF";
    size_t w = 0u;
    out[w++] = '/';
    for (size_t i = 0u; rel_path[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)rel_path[i];
        if (rs_uri_is_unreserved(c)) {
            if (w + 1u >= out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
            out[w++] = (char)c;
        } else {
            if (w + 3u >= out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
            out[w++] = '%';
            out[w++] = k_hex[c >> 4];
            out[w++] = k_hex[c & 0x0fu];
        }
    }
    if (is_dir && out[w - 1u] != '/') {
        if (w + 1u >= out_cap) return PROVEN_ERR_OUT_OF_BOUNDS;
        out[w++] = '/';
    }
    out[w] = '\0';
    if (out_len != nullptr) *out_len = w;
    return PROVEN_OK;
}

static void rs_format_http_date(int64_t unix_sec, char out[64]) {
    static const char *const k_wdays[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const k_mons[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    time_t tt = (unix_sec > 0) ? (time_t)unix_sec : (time_t)0;
    struct tm gmt = { 0 };
#ifdef _WIN32
    if (gmtime_s(&gmt, &tt) != 0) {
        snprintf(out, 64u, "Thu, 01 Jan 1970 00:00:00 GMT");
        return;
    }
#else
    if (gmtime_r(&tt, &gmt) == nullptr) {
        snprintf(out, 64u, "Thu, 01 Jan 1970 00:00:00 GMT");
        return;
    }
#endif
    int wd = (gmt.tm_wday >= 0 && gmt.tm_wday < 7) ? gmt.tm_wday : 0;
    int mo = (gmt.tm_mon >= 0 && gmt.tm_mon < 12) ? gmt.tm_mon : 0;
    snprintf(out, 64u, "%s, %02d %s %04d %02d:%02d:%02d GMT",
             k_wdays[wd], gmt.tm_mday, k_mons[mo], gmt.tm_year + 1900,
             gmt.tm_hour, gmt.tm_min, gmt.tm_sec);
}

static proven_err_t rs_webdav_send_mux(
    rs_webdav_server_t *srv,
    int64_t client_id,
    proven_mem_view_t raw) {
    if (srv->tx_cb == nullptr) return PROVEN_ERR_INVALID_STATE;
    if (srv->tx_buf == nullptr) {
        if (!proven_alloc_is_valid(srv->alloc)) return PROVEN_ERR_INVALID_ARG;
        proven_result_mem_mut_t tm = srv->alloc.alloc_fn(
            srv->alloc.ctx, RS_WEBDAV_MUX_HDR_BYTES + RS_WEBDAV_TX_CHUNK, 16u);
        if (!proven_is_ok(tm.err)) return tm.err;
        srv->tx_buf = (uint8_t *)tm.value.ptr;
    }
    uint8_t *frame = srv->tx_buf;
    size_t frame_cap = RS_WEBDAV_MUX_HDR_BYTES + RS_WEBDAV_TX_CHUNK;
    if (raw.size == 0u) {
        size_t flen = 0u;
        proven_err_t err = rs_webdav_mux_encode_frame(
            client_id, (proven_mem_view_t){ .ptr = nullptr, .size = 0u },
            frame, frame_cap, &flen);
        if (!proven_is_ok(err)) return err;
        return srv->tx_cb(srv->tx_ctx, (proven_mem_view_t){ .ptr = frame, .size = flen });
    }
    size_t off = 0u;
    while (off < raw.size) {
        size_t n = raw.size - off;
        if (n > RS_WEBDAV_TX_CHUNK) n = RS_WEBDAV_TX_CHUNK;
        size_t flen = 0u;
        proven_err_t err = rs_webdav_mux_encode_frame(
            client_id, (proven_mem_view_t){ .ptr = raw.ptr + off, .size = n },
            frame, frame_cap, &flen);
        if (!proven_is_ok(err)) return err;
        err = srv->tx_cb(srv->tx_ctx, (proven_mem_view_t){ .ptr = frame, .size = flen });
        if (!proven_is_ok(err)) return err;
        off += n;
    }
    return PROVEN_OK;
}

static void rs_webdav_client_release(rs_webdav_server_t *srv, rs_webdav_client_t *c) {
    if (c->put_handle != nullptr && srv->fs.put_close != nullptr) {
        (void)srv->fs.put_close(srv->fs.ctx, c->put_handle, false);
        c->put_handle = nullptr;
    }
    if (c->hdr_buf != nullptr && srv->alloc.free_fn != nullptr) {
        srv->alloc.free_fn(srv->alloc.ctx, c->hdr_buf);
        c->hdr_buf = nullptr;
    }
    c->in_put = false;
}

static void rs_webdav_client_reset(rs_webdav_server_t *srv, rs_webdav_client_t *c) {
    if (c == nullptr) return;
    rs_webdav_client_release(srv, c);
    memset(c, 0, sizeof(*c));
}

/* Ends the connection after its response. While the guest still sends the request's body the id
 * stays known: a new client under it would read those bytes, the file's contents, as requests. */
static proven_err_t rs_webdav_close_client(rs_webdav_server_t *srv, rs_webdav_client_t *c) {
    if (c->body_left > 0u) {
        rs_webdav_client_release(srv, c);
        c->answered = true;
        return PROVEN_OK;
    }
    int64_t cid = c->client_id;
    rs_webdav_client_reset(srv, c);
    return rs_webdav_send_mux(srv, cid, (proven_mem_view_t){ .ptr = nullptr, .size = 0u });
}

static proven_err_t rs_webdav_send_simple(
    rs_webdav_server_t *srv,
    rs_webdav_client_t *c,
    int status_code,
    const char *reason,
    const char *extra_hdrs,
    const char *body_text) {
    size_t blen = (body_text != nullptr) ? strlen(body_text) : 0u;
    char hdr[1024];
    int n = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "%s"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        status_code, reason,
        (extra_hdrs != nullptr) ? extra_hdrs : "",
        blen);
    if (n <= 0 || (size_t)n >= sizeof(hdr)) return rs_webdav_close_client(srv, c);
    proven_err_t err = rs_webdav_send_mux(
        srv, c->client_id, (proven_mem_view_t){ .ptr = (const uint8_t *)hdr, .size = (size_t)n });
    if (proven_is_ok(err) && blen > 0u && !c->is_head) {
        err = rs_webdav_send_mux(
            srv, c->client_id, (proven_mem_view_t){ .ptr = (const uint8_t *)body_text, .size = blen });
    }
    proven_err_t cerr = rs_webdav_close_client(srv, c);
    return proven_is_ok(err) ? cerr : err;
}

static proven_err_t rs_webdav_send_err_status(
    rs_webdav_server_t *srv,
    rs_webdav_client_t *c,
    proven_err_t fs_err) {
    if (fs_err == PROVEN_ERR_NOT_FOUND) {
        return rs_webdav_send_simple(srv, c, 404, "Not Found", "Content-Type: text/plain\r\n", "Not Found\n");
    }
    if (fs_err == PROVEN_ERR_EXISTS) {
        return rs_webdav_send_simple(srv, c, 405, "Method Not Allowed", nullptr, "");
    }
    if (fs_err == PROVEN_ERR_PERMISSION) {
        return rs_webdav_send_simple(srv, c, 403, "Forbidden", "Content-Type: text/plain\r\n", "Forbidden\n");
    }
    if (fs_err == PROVEN_ERR_BUSY || fs_err == PROVEN_ERR_INVALID_STATE) {
        return rs_webdav_send_simple(srv, c, 409, "Conflict", "Content-Type: text/plain\r\n", "Conflict\n");
    }
    if (fs_err == PROVEN_ERR_NO_SPACE) {
        return rs_webdav_send_simple(srv, c, 507, "Insufficient Storage", "Content-Type: text/plain\r\n", "No space\n");
    }
    if (fs_err == PROVEN_ERR_UNSUPPORTED) {
        return rs_webdav_send_simple(srv, c, 501, "Not Implemented", nullptr, "");
    }
    return rs_webdav_send_simple(srv, c, 500, "Internal Server Error", "Content-Type: text/plain\r\n", "Error\n");
}

/* The first value of a header. One that does not fit in `out` is given as "", never cut: a cut
 * path or length would mean something else. */
static const char *rs_find_header_counted(
    const char *hdrs,
    size_t hdrs_len,
    const char *name,
    char *out,
    size_t out_cap,
    size_t *out_count) {
    if (out != nullptr && out_cap > 0u) out[0] = '\0';
    if (out_count != nullptr) *out_count = 0u;
    if (out == nullptr || out_cap == 0u) return nullptr;
    size_t nlen = strlen(name);
    size_t pos = 0u;
    size_t count = 0u;
    while (pos < hdrs_len) {
        size_t lend = pos;
        while (lend < hdrs_len && hdrs[lend] != '\n') ++lend;
        size_t trim_end = lend;
        if (trim_end > pos && hdrs[trim_end - 1u] == '\r') --trim_end;
        if (trim_end - pos > nlen + 1u &&
            rs_ascii_ci_eq_n(hdrs + pos, name, nlen) &&
            hdrs[pos + nlen] == ':') {
            if (count == 0u) {
                size_t v = pos + nlen + 1u;
                while (v < trim_end && (hdrs[v] == ' ' || hdrs[v] == '\t')) ++v;
                while (trim_end > v && (hdrs[trim_end - 1u] == ' ' || hdrs[trim_end - 1u] == '\t')) {
                    --trim_end;
                }
                size_t copy_n = trim_end - v;
                if (copy_n >= out_cap) copy_n = 0u;
                if (copy_n > 0u) memcpy(out, hdrs + v, copy_n);
                out[copy_n] = '\0';
            }
            ++count;
        }
        pos = (lend < hdrs_len) ? (lend + 1u) : hdrs_len;
    }
    if (out_count != nullptr) *out_count = count;
    return (count > 0u) ? out : nullptr;
}

static const char *rs_find_header_value(
    const char *hdrs,
    size_t hdrs_len,
    const char *name,
    char *out,
    size_t out_cap) {
    return rs_find_header_counted(hdrs, hdrs_len, name, out, out_cap, nullptr);
}

static int rs_parse_u64_dec_status(const char *s, uint64_t max_val, uint64_t *out) {
    if (s == nullptr || *s < '0' || *s > '9') return 1;
    for (size_t i = 0u; s[i] != '\0'; ++i) {
        if (s[i] < '0' || s[i] > '9') return 1;
    }
    uint64_t acc = 0u;
    for (size_t i = 0u; s[i] != '\0'; ++i) {
        uint64_t d = (uint64_t)(s[i] - '0');
        if (acc > (max_val - d) / 10u) return 2;
        acc = acc * 10u + d;
    }
    *out = acc;
    return 0;
}

static bool rs_parse_u64_dec(const char *s, uint64_t max_val, uint64_t *out) {
    return rs_parse_u64_dec_status(s, max_val, out) == 0;
}

static int rs_webdav_check_framing(
    const char *hdrs,
    size_t hdrs_len,
    bool is_put,
    bool *out_chunked,
    uint64_t *out_clen,
    bool *out_has_cl) {
    if (out_chunked != nullptr) *out_chunked = false;
    if (out_clen != nullptr) *out_clen = 0u;
    if (out_has_cl != nullptr) *out_has_cl = false;

    char te_buf[64];
    size_t te_cnt = 0u;
    const char *teh = rs_find_header_counted(
        hdrs, hdrs_len, "Transfer-Encoding", te_buf, sizeof(te_buf), &te_cnt);
    char cl_buf[64];
    size_t cl_cnt = 0u;
    const char *clh = rs_find_header_counted(
        hdrs, hdrs_len, "Content-Length", cl_buf, sizeof(cl_buf), &cl_cnt);

    if (cl_cnt > 1u || (cl_cnt > 0u && te_cnt > 0u)) return 400;
    if (te_cnt > 1u) return 501;
    if (te_cnt == 1u) {
        if (!is_put || teh == nullptr || !rs_ascii_ci_eq(teh, "chunked")) {
            return 501;
        }
        if (out_chunked != nullptr) *out_chunked = true;
        return 0;
    }
    if (cl_cnt == 1u && clh != nullptr) {
        if (out_has_cl != nullptr) *out_has_cl = true;
        uint64_t max_val = is_put ? RS_WEBDAV_MAX_PUT_BYTES : UINT64_MAX;
        int ps = rs_parse_u64_dec_status(clh, max_val, out_clen);
        if (ps == 1) return 400;
        if (ps == 2) return 413;
    }
    return 0;
}

typedef enum { RS_RANGE_NONE = 0, RS_RANGE_OK, RS_RANGE_UNSATISFIABLE } rs_range_t;

/* RS_RANGE_NONE for a header this server does not understand: it is ignored (RFC 9110 14.2). */
static rs_range_t rs_parse_byte_range(const char *hdr, uint64_t file_size, uint64_t *out_start, uint64_t *out_end) {
    if (hdr == nullptr || !rs_ascii_ci_eq_n(hdr, "bytes=", 6u)) return RS_RANGE_NONE;
    const char *p = hdr + 6u;
    const char *dash = strchr(p, '-');
    if (dash == nullptr || strchr(dash + 1u, ',') != nullptr) return RS_RANGE_NONE;
    if (dash == p) {
        uint64_t suffix = 0u;
        if (!rs_parse_u64_dec(dash + 1u, UINT64_MAX, &suffix)) return RS_RANGE_NONE;
        if (suffix == 0u || file_size == 0u) return RS_RANGE_UNSATISFIABLE;
        *out_start = (suffix >= file_size) ? 0u : (file_size - suffix);
        *out_end = file_size - 1u;
        return RS_RANGE_OK;
    }
    char sbuf[32];
    size_t slen = (size_t)(dash - p);
    if (slen >= sizeof(sbuf)) return RS_RANGE_NONE;
    memcpy(sbuf, p, slen);
    sbuf[slen] = '\0';
    uint64_t start = 0u;
    if (!rs_parse_u64_dec(sbuf, UINT64_MAX, &start)) return RS_RANGE_NONE;
    uint64_t end = UINT64_MAX;
    if (dash[1u] != '\0' && (!rs_parse_u64_dec(dash + 1u, UINT64_MAX, &end) || end < start)) return RS_RANGE_NONE;
    if (start >= file_size) return RS_RANGE_UNSATISFIABLE;
    if (end >= file_size) end = file_size - 1u;
    *out_start = start;
    *out_end = end;
    return RS_RANGE_OK;
}

static proven_err_t rs_u8str_append_cstr(proven_allocator_t alloc, proven_u8str_t *u, const char *s) {
    if (s == nullptr) return PROVEN_OK;
    return proven_u8str_append_grow(
        alloc, u, (proven_u8str_view_t){ .ptr = (const uint8_t *)s, .size = strlen(s) });
}

static proven_err_t rs_append_propfind_entry(
    proven_allocator_t alloc,
    proven_u8str_t *xml,
    const char *rel_path,
    const rs_webdav_entry_t *ent) {
    char href[4096];
    size_t hlen = 0u;
    if (!proven_is_ok(rs_webdav_uri_encode_path(rel_path, ent->is_dir, href, sizeof(href), &hlen))) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    const char *base = (ent->name[0] != '\0') ? ent->name : "/";
    char esc_name[1600];
    size_t elen = 0u;
    if (!proven_is_ok(rs_webdav_xml_escape(base, esc_name, sizeof(esc_name), &elen))) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    char esc_href[4608];
    if (!proven_is_ok(rs_webdav_xml_escape(href, esc_href, sizeof(esc_href), &elen))) {
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }

    char dstr[64];
    rs_format_http_date(ent->mtime_unix, dstr);

    if (!proven_is_ok(rs_u8str_append_cstr(alloc, xml, "<D:response><D:href>")) ||
        !proven_is_ok(rs_u8str_append_cstr(alloc, xml, esc_href)) ||
        !proven_is_ok(rs_u8str_append_cstr(alloc, xml, "</D:href><D:propstat><D:prop><D:displayname>")) ||
        !proven_is_ok(rs_u8str_append_cstr(alloc, xml, esc_name)) ||
        !proven_is_ok(rs_u8str_append_cstr(alloc, xml, "</D:displayname>"))) {
        return PROVEN_ERR_NOMEM;
    }
    if (ent->is_dir) {
        if (!proven_is_ok(rs_u8str_append_cstr(alloc, xml, "<D:resourcetype><D:collection/></D:resourcetype>"))) {
            return PROVEN_ERR_NOMEM;
        }
    } else {
        char props[256];
        int pn = snprintf(
            props, sizeof(props),
            "<D:resourcetype/><D:getcontentlength>%llu</D:getcontentlength>"
            "<D:getcontenttype>application/octet-stream</D:getcontenttype>"
            "<D:getetag>\"%llx-%llx\"</D:getetag>",
            (unsigned long long)ent->size,
            (unsigned long long)ent->size,
            (unsigned long long)ent->mtime_unix);
        if (pn <= 0 || (size_t)pn >= sizeof(props)) return PROVEN_ERR_OUT_OF_BOUNDS;
        if (!proven_is_ok(rs_u8str_append_cstr(alloc, xml, props))) return PROVEN_ERR_NOMEM;
    }
    char tail[256];
    int tn = snprintf(
        tail, sizeof(tail),
        "<D:getlastmodified>%s</D:getlastmodified>"
        "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>",
        dstr);
    if (tn <= 0 || (size_t)tn >= sizeof(tail)) return PROVEN_ERR_OUT_OF_BOUNDS;
    return rs_u8str_append_cstr(alloc, xml, tail);
}

/* The entries of folder `rel`. More than RS_WEBDAV_LIST_MAX is an error (507), not a short list. */
static proven_err_t rs_append_children(rs_webdav_server_t *srv, proven_u8str_t *xml, const char *rel) {
    proven_err_t err = PROVEN_ERR_OUT_OF_BOUNDS;
    rs_webdav_entry_t *entries = nullptr;
    size_t count = 0u;
    for (size_t cap = RS_WEBDAV_LIST_CAP; cap <= RS_WEBDAV_LIST_MAX; cap *= 2u) {
        proven_result_mem_mut_t m = srv->alloc.alloc_fn(srv->alloc.ctx, sizeof(*entries) * cap, 16u);
        if (!proven_is_ok(m.err)) return m.err;
        entries = (rs_webdav_entry_t *)m.value.ptr;
        count = 0u;
        err = srv->fs.list_dir(srv->fs.ctx, rel, entries, cap, &count);
        if (err != PROVEN_ERR_OUT_OF_BOUNDS) break;
        srv->alloc.free_fn(srv->alloc.ctx, entries);
        entries = nullptr;
    }
    if (entries == nullptr) return PROVEN_ERR_NO_SPACE;

    for (size_t i = 0u; proven_is_ok(err) && i < count; ++i) {
        char child_rel[2048];
        int n = snprintf(child_rel, sizeof(child_rel), "%s%s%s", rel, rel[0] != '\0' ? "/" : "", entries[i].name);
        if (n < 0 || (size_t)n >= sizeof(child_rel)) continue;
        err = rs_append_propfind_entry(srv->alloc, xml, child_rel, &entries[i]);
        if (err == PROVEN_ERR_OUT_OF_BOUNDS) err = PROVEN_OK;   /* a name too long to give: only it is left out */
    }
    srv->alloc.free_fn(srv->alloc.ctx, entries);
    return err;
}

static proven_err_t rs_handle_propfind(
    rs_webdav_server_t *srv,
    rs_webdav_client_t *c,
    const char *rel,
    const char *depth_hdr) {
    if (srv->fs.stat == nullptr) {
        return rs_webdav_send_simple(srv, c, 501, "Not Implemented", nullptr, "");
    }
    if (!proven_alloc_is_valid(srv->alloc)) {
        return rs_webdav_send_simple(srv, c, 500, "Internal Server Error", nullptr, "");
    }
    rs_webdav_entry_t self = { 0 };
    proven_err_t ferr = srv->fs.stat(srv->fs.ctx, rel, &self);
    if (!proven_is_ok(ferr)) return rs_webdav_send_err_status(srv, c, ferr);

    int depth = 1;
    if (depth_hdr != nullptr) {
        if (strcmp(depth_hdr, "0") == 0) depth = 0;
        else if (strcmp(depth_hdr, "1") == 0) depth = 1;
        else {
            return rs_webdav_send_simple(srv, c, 403, "Forbidden", "Content-Type: text/plain\r\n", "Depth infinity forbidden\n");
        }
    }

    proven_result_u8str_t rxml = proven_u8str_create(srv->alloc, 4u * 1024u * 1024u);
    if (!proven_is_ok(rxml.err)) {
        return rs_webdav_send_err_status(srv, c, rxml.err);
    }
    proven_u8str_t xml = rxml.value;
    proven_err_t err = rs_u8str_append_cstr(
        srv->alloc, &xml,
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<D:multistatus xmlns:D=\"DAV:\">");
    if (proven_is_ok(err)) {
        err = rs_append_propfind_entry(srv->alloc, &xml, rel, &self);
    }

    if (proven_is_ok(err) && depth == 1 && self.is_dir && srv->fs.list_dir != nullptr) {
        err = rs_append_children(srv, &xml, rel);
    }

    if (proven_is_ok(err)) {
        err = rs_u8str_append_cstr(srv->alloc, &xml, "</D:multistatus>");
    }
    if (!proven_is_ok(err)) {
        proven_u8str_destroy(srv->alloc, &xml);
        return rs_webdav_send_err_status(srv, c, err);
    }

    proven_u8str_view_t xv = proven_u8str_as_view(&xml);
    char hdr[256];
    int hn = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 207 Multi-Status\r\n"
        "Content-Type: application/xml; charset=\"utf-8\"\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        xv.size);
    if (hn <= 0 || (size_t)hn >= sizeof(hdr)) {
        proven_u8str_destroy(srv->alloc, &xml);
        return rs_webdav_send_err_status(srv, c, PROVEN_ERR_OUT_OF_BOUNDS);
    }
    proven_err_t serr = rs_webdav_send_mux(
        srv, c->client_id, (proven_mem_view_t){ .ptr = (const uint8_t *)hdr, .size = (size_t)hn });
    if (proven_is_ok(serr) && xv.size > 0u) {
        serr = rs_webdav_send_mux(
            srv, c->client_id, (proven_mem_view_t){ .ptr = xv.ptr, .size = xv.size });
    }
    proven_u8str_destroy(srv->alloc, &xml);
    proven_err_t cerr = rs_webdav_close_client(srv, c);
    return proven_is_ok(serr) ? cerr : serr;
}

/* Sends the open file `gh`. Only an error of the channel is returned: a file that cannot be read
 * ends this connection short of its Content-Length, which tells the guest. */
static proven_err_t rs_send_file(
    rs_webdav_server_t *srv, rs_webdav_client_t *c, void *gh, const rs_webdav_entry_t *st, const char *range_hdr) {
    uint64_t start = 0u, end = 0u;
    rs_range_t rg = rs_parse_byte_range(range_hdr, st->size, &start, &end);
    if (rg == RS_RANGE_UNSATISFIABLE) {
        char cr[96];
        snprintf(cr, sizeof(cr), "Content-Range: bytes */%llu\r\n", (unsigned long long)st->size);
        return rs_webdav_send_simple(srv, c, 416, "Range Not Satisfiable", cr, "");
    }
    uint64_t rem = (rg == RS_RANGE_OK) ? end - start + 1u : st->size;

    if (!c->is_head && rem > 0u && srv->io_buf == nullptr) {
        if (!proven_alloc_is_valid(srv->alloc)) return rs_webdav_send_err_status(srv, c, PROVEN_ERR_NOMEM);
        proven_result_mem_mut_t bm = srv->alloc.alloc_fn(srv->alloc.ctx, RS_WEBDAV_IO_CHUNK, 16u);
        if (!proven_is_ok(bm.err)) return rs_webdav_send_err_status(srv, c, bm.err);
        srv->io_buf = (uint8_t *)bm.value.ptr;
    }

    char dstr[64], part[96] = "";
    rs_format_http_date(st->mtime_unix, dstr);
    if (rg == RS_RANGE_OK) {
        snprintf(part, sizeof(part), "Content-Range: bytes %llu-%llu/%llu\r\n",
                 (unsigned long long)start, (unsigned long long)end, (unsigned long long)st->size);
    }
    char hdr[512];
    int hn = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Accept-Ranges: bytes\r\n"
        "Last-Modified: %s\r\n"
        "ETag: \"%llx-%llx\"\r\n"
        "%s"
        "Content-Length: %llu\r\n"
        "Connection: close\r\n\r\n",
        rg == RS_RANGE_OK ? "206 Partial Content" : "200 OK", dstr,
        (unsigned long long)st->size, (unsigned long long)st->mtime_unix, part, (unsigned long long)rem);
    if (hn <= 0 || (size_t)hn >= sizeof(hdr)) {
        return rs_webdav_send_simple(srv, c, 500, "Internal Server Error", nullptr, "");
    }

    proven_err_t err = rs_webdav_send_mux(
        srv, c->client_id, (proven_mem_view_t){ .ptr = (const uint8_t *)hdr, .size = (size_t)hn });
    while (proven_is_ok(err) && !c->is_head && rem > 0u) {
        size_t want = (rem > RS_WEBDAV_IO_CHUNK) ? RS_WEBDAV_IO_CHUNK : (size_t)rem;
        size_t got = 0u;
        proven_err_t ferr = srv->fs.get_read(srv->fs.ctx, gh, start, srv->io_buf, want, &got);
        if (!proven_is_ok(ferr) || got == 0u || got > want) break;
        err = rs_webdav_send_mux(srv, c->client_id, (proven_mem_view_t){ .ptr = srv->io_buf, .size = got });
        start += (uint64_t)got;
        rem -= (uint64_t)got;
    }
    proven_err_t cerr = rs_webdav_close_client(srv, c);
    return proven_is_ok(err) ? cerr : err;
}

static proven_err_t rs_handle_get_head(
    rs_webdav_server_t *srv, rs_webdav_client_t *c, const char *rel, const char *range_hdr) {
    if (srv->fs.get_open == nullptr || srv->fs.get_read == nullptr || srv->fs.get_close == nullptr) {
        return rs_webdav_send_simple(srv, c, 501, "Not Implemented", nullptr, "");
    }
    rs_webdav_entry_t st = { 0 };
    void *gh = nullptr;
    proven_err_t ferr = srv->fs.get_open(srv->fs.ctx, rel, &gh, &st);
    if (!proven_is_ok(ferr)) return rs_webdav_send_err_status(srv, c, ferr);
    proven_err_t err = st.is_dir
        ? rs_webdav_send_simple(srv, c, 405, "Method Not Allowed", "Allow: OPTIONS, PROPFIND, MKCOL, DELETE\r\n", "")
        : rs_send_file(srv, c, gh, &st, range_hdr);
    if (gh != nullptr) srv->fs.get_close(srv->fs.ctx, gh);
    return err;
}

static proven_err_t rs_webdav_finish_put(rs_webdav_server_t *srv, rs_webdav_client_t *c) {
    void *h = c->put_handle;
    bool existed = c->put_existed;
    c->put_handle = nullptr;
    c->in_put = false;
    c->put_chunked = false;
    c->body_left = 0u;
    proven_err_t cerr = srv->fs.put_close(srv->fs.ctx, h, true);
    if (!proven_is_ok(cerr)) return rs_webdav_send_err_status(srv, c, cerr);
    if (existed) return rs_webdav_send_simple(srv, c, 204, "No Content", nullptr, "");
    return rs_webdav_send_simple(srv, c, 201, "Created", nullptr, "");
}

static proven_err_t rs_webdav_feed_put_bytes(
    rs_webdav_server_t *srv,
    rs_webdav_client_t *c,
    const uint8_t *data,
    size_t len) {
    if (!c->put_chunked) {
        size_t take = (len > c->put_remaining) ? (size_t)c->put_remaining : len;
        if (take > 0u) {
            proven_err_t werr = srv->fs.put_write(srv->fs.ctx, c->put_handle, data, take);
            if (!proven_is_ok(werr)) return rs_webdav_send_err_status(srv, c, werr);
            c->put_remaining -= (uint64_t)take;
            c->put_written += (uint64_t)take;
        }
        if (c->put_remaining == 0u) {
            return rs_webdav_finish_put(srv, c);
        }
        return PROVEN_OK;
    }

    /* Chunked Transfer-Encoding decoder (RFC 9112 §7.1) */
    size_t pos = 0u;
    while (pos < len) {
        if (c->chunk_state == 0u || c->chunk_state == 2u) {
            char ch = (char)data[pos++];
            if (ch == '\n') {
                if (c->line_len == 0u || c->line_buf[c->line_len - 1u] != '\r') {
                    return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
                }
                c->line_buf[--c->line_len] = '\0';
                if (c->chunk_state == 2u) {
                    if (c->line_len != 0u) {
                        return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
                    }
                    c->chunk_state = 0u;
                    c->line_len = 0u;
                    continue;
                }
                char *semi = strchr(c->line_buf, ';');
                if (semi != nullptr) *semi = '\0';
                size_t hlen = strlen(c->line_buf);
                while (hlen > 0u && (c->line_buf[hlen - 1u] == ' ' || c->line_buf[hlen - 1u] == '\t')) {
                    c->line_buf[--hlen] = '\0';
                }
                uint64_t sz = 0u;
                bool ok_hex = (hlen > 0u);
                for (size_t i = 0u; i < hlen; ++i) {
                    int hv = rs_ascii_hex_val(c->line_buf[i]);
                    if (hv < 0 || sz > (RS_WEBDAV_MAX_PUT_BYTES >> 4)) {
                        ok_hex = false;
                        break;
                    }
                    sz = (sz << 4) | (uint64_t)hv;
                }
                c->line_len = 0u;
                if (!ok_hex || sz > RS_WEBDAV_MAX_PUT_BYTES ||
                    c->put_written > RS_WEBDAV_MAX_PUT_BYTES - sz) {
                    return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
                }
                if (sz == 0u) {
                    c->chunk_state = 3u;
                    c->trailer_line_len = 0u;
                    c->trailer_total = 0u;
                    c->trailer_prev_cr = false;
                    continue;
                }
                c->put_remaining = sz;
                c->chunk_state = 1u;
            } else if (c->line_len + 1u < sizeof(c->line_buf)) {
                c->line_buf[c->line_len++] = ch;
            } else {
                return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
            }
        } else if (c->chunk_state == 3u) {
            char ch = (char)data[pos++];
            if (++c->trailer_total > 4096u) {
                return rs_webdav_send_simple(srv, c, 431, "Request Header Fields Too Large", nullptr, "");
            }
            if (ch == '\n') {
                if (!c->trailer_prev_cr) {
                    return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
                }
                if (c->trailer_line_len == 0u) {
                    return rs_webdav_finish_put(srv, c);
                }
                c->trailer_line_len = 0u;
                c->trailer_prev_cr = false;
            } else if (ch == '\r') {
                if (c->trailer_prev_cr) {
                    return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
                }
                c->trailer_prev_cr = true;
            } else {
                if (c->trailer_prev_cr) {
                    return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
                }
                ++c->trailer_line_len;
            }
        } else {
            size_t avail = len - pos;
            size_t take = (avail > c->put_remaining) ? (size_t)c->put_remaining : avail;
            if (take > 0u) {
                proven_err_t werr = srv->fs.put_write(srv->fs.ctx, c->put_handle, data + pos, take);
                if (!proven_is_ok(werr)) return rs_webdav_send_err_status(srv, c, werr);
                pos += take;
                c->put_remaining -= (uint64_t)take;
                c->put_written += (uint64_t)take;
            }
            if (c->put_remaining == 0u) {
                c->chunk_state = 2u;
                c->line_len = 0u;
            }
        }
    }
    return PROVEN_OK;
}

typedef struct {
    char           rel[2048];
    const char    *hdrs;        /* in hdr_buf: gone once a response is sent */
    size_t         hdrs_len;
    bool           chunked;
    uint64_t       clen;
    const uint8_t *body[2];     /* the part of the body that came with the headers */
    size_t         body_len[2];
} rs_webdav_req_t;

static proven_err_t rs_do_options(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    (void)rq;
    const char *allow = srv->readonly
        ? "DAV: 1, 2\r\nMS-Author-Via: DAV\r\nAllow: OPTIONS, HEAD, GET, PROPFIND\r\n"
        : "DAV: 1, 2\r\nMS-Author-Via: DAV\r\nAllow: OPTIONS, HEAD, GET, PROPFIND, PROPPATCH, MKCOL, PUT, DELETE, MOVE, COPY, LOCK, UNLOCK\r\n";
    return rs_webdav_send_simple(srv, c, 200, "OK", allow, "");
}

static proven_err_t rs_do_propfind(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    char depth_buf[32];
    const char *dh = rs_find_header_value(rq->hdrs, rq->hdrs_len, "Depth", depth_buf, sizeof(depth_buf));
    return rs_handle_propfind(srv, c, rq->rel, dh);
}

static proven_err_t rs_do_get(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    char range_buf[128];
    return rs_handle_get_head(
        srv, c, rq->rel, rs_find_header_value(rq->hdrs, rq->hdrs_len, "Range", range_buf, sizeof(range_buf)));
}

static proven_err_t rs_do_proppatch(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    char xml[3072];
    char href[2304];
    size_t hlen = 0u;
    if (!proven_is_ok(rs_webdav_uri_encode_path(rq->rel, false, href, sizeof(href), &hlen))) {
        return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
    }
    int xn = snprintf(
        xml, sizeof(xml),
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<D:multistatus xmlns:D=\"DAV:\"><D:response><D:href>%s</D:href>"
        "<D:propstat><D:prop/><D:status>HTTP/1.1 200 OK</D:status></D:propstat>"
        "</D:response></D:multistatus>",
        href);
    if (xn <= 0 || (size_t)xn >= sizeof(xml)) {
        return rs_webdav_send_simple(srv, c, 500, "Internal Server Error", nullptr, "");
    }
    return rs_webdav_send_simple(
        srv, c, 207, "Multi-Status",
        "Content-Type: application/xml; charset=\"utf-8\"\r\n", xml);
}

static proven_err_t rs_do_lock(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    bool created = false;
    if (srv->fs.stat != nullptr) {
        rs_webdav_entry_t lst = { 0 };
        proven_err_t lerr = srv->fs.stat(srv->fs.ctx, rq->rel, &lst);
        if (lerr == PROVEN_ERR_NOT_FOUND && rq->rel[0] != '\0') {
            if (srv->fs.put_open == nullptr || srv->fs.put_close == nullptr) {
                return rs_webdav_send_err_status(srv, c, PROVEN_ERR_NOT_FOUND);
            }
            void *lph = nullptr;
            bool lexisted = false;
            proven_err_t oerr = srv->fs.put_open(srv->fs.ctx, rq->rel, &lph, &lexisted);
            if (!proven_is_ok(oerr)) return rs_webdav_send_err_status(srv, c, oerr);
            proven_err_t cerr = srv->fs.put_close(srv->fs.ctx, lph, true);
            if (!proven_is_ok(cerr)) return rs_webdav_send_err_status(srv, c, cerr);
            created = !lexisted;
        } else if (!proven_is_ok(lerr)) {
            return rs_webdav_send_err_status(srv, c, lerr);
        }
    }
    uint64_t tok = ++srv->lock_seq;
    char body[512];
    char extra[160];
    int en = snprintf(
        extra, sizeof(extra),
        "Content-Type: application/xml; charset=\"utf-8\"\r\n"
        "Lock-Token: <opaquelocktoken:rubraspice-%llu>\r\n",
        (unsigned long long)tok);
    int bn = snprintf(
        body, sizeof(body),
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<D:prop xmlns:D=\"DAV:\"><D:lockdiscovery><D:activelock>"
        "<D:locktype><D:write/></D:locktype>"
        "<D:lockscope><D:exclusive/></D:lockscope>"
        "<D:depth>0</D:depth>"
        "<D:timeout>Second-3600</D:timeout>"
        "<D:locktoken><D:href>opaquelocktoken:rubraspice-%llu</D:href></D:locktoken>"
        "</D:activelock></D:lockdiscovery></D:prop>",
        (unsigned long long)tok);
    if (en <= 0 || (size_t)en >= sizeof(extra) || bn <= 0 || (size_t)bn >= sizeof(body)) {
        return rs_webdav_send_simple(srv, c, 500, "Internal Server Error", nullptr, "");
    }
    return rs_webdav_send_simple(
        srv, c, created ? 201 : 200, created ? "Created" : "OK", extra, body);
}

static proven_err_t rs_do_unlock(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    (void)rq;
    return rs_webdav_send_simple(srv, c, 204, "No Content", nullptr, "");
}

static proven_err_t rs_do_mkcol(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    if (rq->rel[0] == '\0') {
        return rs_webdav_send_simple(srv, c, 405, "Method Not Allowed", nullptr, "");
    }
    if (srv->fs.mkdir == nullptr) {
        return rs_webdav_send_simple(srv, c, 501, "Not Implemented", nullptr, "");
    }
    proven_err_t ferr = srv->fs.mkdir(srv->fs.ctx, rq->rel);
    if (!proven_is_ok(ferr)) return rs_webdav_send_err_status(srv, c, ferr);
    return rs_webdav_send_simple(srv, c, 201, "Created", nullptr, "");
}

static proven_err_t rs_do_delete(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    if (rq->rel[0] == '\0') {
        return rs_webdav_send_simple(srv, c, 403, "Forbidden", "Content-Type: text/plain\r\n", "Cannot delete root\n");
    }
    if (srv->fs.remove == nullptr) {
        return rs_webdav_send_simple(srv, c, 501, "Not Implemented", nullptr, "");
    }
    proven_err_t ferr = srv->fs.remove(srv->fs.ctx, rq->rel);
    if (!proven_is_ok(ferr)) return rs_webdav_send_err_status(srv, c, ferr);
    return rs_webdav_send_simple(srv, c, 204, "No Content", nullptr, "");
}

static proven_err_t rs_do_transfer(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq, bool is_move) {
    char val_buf[2048];
    if (rq->rel[0] == '\0') {
        return rs_webdav_send_simple(srv, c, 403, "Forbidden", nullptr, "");
    }
    const char *dh = rs_find_header_value(rq->hdrs, rq->hdrs_len, "Destination", val_buf, sizeof(val_buf));
    if (dh == nullptr || dh[0] == '\0') {   /* none, or longer than any path here */
        return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
    }
    char dst_rel[2048];
    if (!proven_is_ok(rs_webdav_extract_dest_path(dh, dst_rel, sizeof(dst_rel))) || dst_rel[0] == '\0') {
        return rs_webdav_send_simple(srv, c, 403, "Forbidden", nullptr, "");
    }
    char ov_buf[16];
    const char *ovh = rs_find_header_value(rq->hdrs, rq->hdrs_len, "Overwrite", ov_buf, sizeof(ov_buf));
    bool overwrite = (ovh == nullptr || !rs_ascii_ci_eq(ovh, "F"));
    bool dst_existed = false;
    if (srv->fs.stat != nullptr) {
        rs_webdav_entry_t dst_st = { 0 };
        proven_err_t derr = srv->fs.stat(srv->fs.ctx, dst_rel, &dst_st);
        if (proven_is_ok(derr)) {
            dst_existed = true;
            if (!overwrite) {
                return rs_webdav_send_simple(srv, c, 412, "Precondition Failed", nullptr, "");
            }
        } else if (derr != PROVEN_ERR_NOT_FOUND) {
            return rs_webdav_send_err_status(srv, c, derr);
        }
    }
    proven_err_t ferr = is_move
        ? (srv->fs.move != nullptr ? srv->fs.move(srv->fs.ctx, rq->rel, dst_rel, overwrite) : PROVEN_ERR_UNSUPPORTED)
        : (srv->fs.copy != nullptr ? srv->fs.copy(srv->fs.ctx, rq->rel, dst_rel, overwrite) : PROVEN_ERR_UNSUPPORTED);
    if (!proven_is_ok(ferr)) return rs_webdav_send_err_status(srv, c, ferr);
    if (dst_existed) return rs_webdav_send_simple(srv, c, 204, "No Content", nullptr, "");
    return rs_webdav_send_simple(srv, c, 201, "Created", nullptr, "");
}

static proven_err_t rs_do_move(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    return rs_do_transfer(srv, c, rq, true);
}

static proven_err_t rs_do_copy(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    return rs_do_transfer(srv, c, rq, false);
}

static proven_err_t rs_do_put(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq) {
    if (rq->rel[0] == '\0') {
        return rs_webdav_send_simple(srv, c, 405, "Method Not Allowed", nullptr, "");
    }
    if (srv->fs.put_open == nullptr || srv->fs.put_write == nullptr || srv->fs.put_close == nullptr) {
        return rs_webdav_send_simple(srv, c, 501, "Not Implemented", nullptr, "");
    }
    void *ph = nullptr;
    bool existed = false;
    proven_err_t ferr = srv->fs.put_open(srv->fs.ctx, rq->rel, &ph, &existed);
    if (!proven_is_ok(ferr)) return rs_webdav_send_err_status(srv, c, ferr);

    char exp_buf[64];
    const char *exph = rs_find_header_value(rq->hdrs, rq->hdrs_len, "Expect", exp_buf, sizeof(exp_buf));
    if (exph != nullptr && rs_ascii_ci_eq(exph, "100-continue")) {
        static const char k_100[] = "HTTP/1.1 100 Continue\r\n\r\n";
        (void)rs_webdav_send_mux(
            srv, c->client_id, (proven_mem_view_t){ .ptr = (const uint8_t *)k_100, .size = sizeof(k_100) - 1u });
    }

    c->in_put = true;
    c->put_handle = ph;
    c->put_existed = existed;
    c->put_chunked = rq->chunked;
    c->chunk_state = 0u;
    c->line_len = 0u;
    c->trailer_line_len = 0u;
    c->trailer_total = 0u;
    c->trailer_prev_cr = false;
    c->put_remaining = rq->clen;
    c->put_written = 0u;

    if (!rq->chunked && rq->clen == 0u) return rs_webdav_finish_put(srv, c);
    /* body[0] is in hdr_buf, which lives until this connection ends: in_put says so */
    proven_err_t err = PROVEN_OK;
    for (size_t i = 0u; i < 2u && proven_is_ok(err) && c->in_put; ++i) {
        if (rq->body_len[i] > 0u) err = rs_webdav_feed_put_bytes(srv, c, rq->body[i], rq->body_len[i]);
    }
    return err;
}

static const struct {
    const char *name;
    bool        writes;
    proven_err_t (*run)(rs_webdav_server_t *srv, rs_webdav_client_t *c, const rs_webdav_req_t *rq);
} k_rs_webdav_methods[] = {
    { "OPTIONS", false, rs_do_options },
    { "PROPFIND", false, rs_do_propfind },
    { "GET", false, rs_do_get },
    { "HEAD", false, rs_do_get },
    { "PROPPATCH", true, rs_do_proppatch },
    { "LOCK", true, rs_do_lock },
    { "UNLOCK", true, rs_do_unlock },
    { "MKCOL", true, rs_do_mkcol },
    { "DELETE", true, rs_do_delete },
    { "MOVE", true, rs_do_move },
    { "COPY", true, rs_do_copy },
    { "PUT", true, rs_do_put },
};

static proven_err_t rs_webdav_send_framing_error(rs_webdav_server_t *srv, rs_webdav_client_t *c, int code) {
    if (code == 413) return rs_webdav_send_simple(srv, c, 413, "Payload Too Large", nullptr, "");
    if (code == 501) return rs_webdav_send_simple(srv, c, 501, "Not Implemented", nullptr, "");
    return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
}

static proven_err_t rs_webdav_dispatch_request(
    rs_webdav_server_t *srv,
    rs_webdav_client_t *c,
    size_t hdr_end,
    const uint8_t *extra_ptr,
    size_t extra_len) {
    ++srv->req_count;
    const char *hb = (const char *)c->hdr_buf;

    size_t rline_end = 0u;
    while (rline_end < hdr_end && hb[rline_end] != '\n') ++rline_end;
    size_t rline_len = rline_end;
    if (rline_len > 0u && hb[rline_len - 1u] == '\r') --rline_len;

    const char *sp1 = memchr(hb, ' ', rline_len);
    if (sp1 == nullptr) {
        return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
    }
    size_t mlen = (size_t)(sp1 - hb);
    if (mlen == 0u || mlen >= 32u) {
        return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
    }
    char method[32];
    memcpy(method, hb, mlen);
    method[mlen] = '\0';
    c->is_head = rs_ascii_ci_eq(method, "HEAD");
    const bool is_put = rs_ascii_ci_eq(method, "PUT");
    if (is_put) c->body_left = UINT64_MAX;   /* until its framing is known */

    /* The framing first: a request refused below still has its body to come. */
    rs_webdav_req_t rq = { 0 };
    rq.hdrs = hb + rline_end + (rline_end < hdr_end ? 1u : 0u);
    rq.hdrs_len = (size_t)((hb + hdr_end) - rq.hdrs);
    int fcode = rs_webdav_check_framing(rq.hdrs, rq.hdrs_len, is_put, &rq.chunked, &rq.clen, nullptr);
    if (fcode != 0) return rs_webdav_send_framing_error(srv, c, fcode);
    if (is_put) {
        rq.body[0] = c->hdr_buf + hdr_end;
        rq.body_len[0] = c->hdr_len - hdr_end;
        rq.body[1] = extra_ptr;
        rq.body_len[1] = extra_len;
        if (!rq.chunked) {
            uint64_t have = (uint64_t)rq.body_len[0] + (uint64_t)extra_len;
            c->body_left = rq.clen > have ? rq.clen - have : 0u;
        }
    }

    const char *tstart = sp1 + 1u;
    while ((size_t)(tstart - hb) < rline_len && *tstart == ' ') ++tstart;
    const char *sp2 = memchr(tstart, ' ', (size_t)(hb + rline_len - tstart));
    if (sp2 == nullptr || sp2 == tstart) {
        return rs_webdav_send_simple(srv, c, 400, "Bad Request", nullptr, "");
    }
    size_t tlen = (size_t)(sp2 - tstart);
    if (tlen >= 2048u) {
        return rs_webdav_send_simple(srv, c, 414, "URI Too Long", nullptr, "");
    }
    char target[2048];
    memcpy(target, tstart, tlen);
    target[tlen] = '\0';

    if (strcmp(target, "*") == 0 && rs_ascii_ci_eq(method, "OPTIONS")) {
        rq.rel[0] = '\0';
    } else if (!proven_is_ok(rs_webdav_extract_dest_path(target, rq.rel, sizeof(rq.rel)))) {
        return rs_webdav_send_simple(srv, c, 403, "Forbidden", "Content-Type: text/plain\r\n", "Invalid path\n");
    }

    for (size_t i = 0u; i < sizeof(k_rs_webdav_methods) / sizeof(k_rs_webdav_methods[0]); ++i) {
        if (!rs_ascii_ci_eq(method, k_rs_webdav_methods[i].name)) continue;
        if (srv->readonly && k_rs_webdav_methods[i].writes) break;
        return k_rs_webdav_methods[i].run(srv, c, &rq);
    }
    if (srv->readonly) {
        return rs_webdav_send_simple(srv, c, 403, "Forbidden", "Content-Type: text/plain\r\n", "Share is read-only\n");
    }
    return rs_webdav_send_simple(srv, c, 405, "Method Not Allowed", nullptr, "");
}

void rs_webdav_server_init(
    rs_webdav_server_t *srv,
    proven_allocator_t alloc,
    const rs_webdav_fs_t *fs,
    bool readonly,
    rs_webdav_tx_cb_t tx_cb,
    void *tx_ctx) {
    if (srv == nullptr) return;
    memset(srv, 0, sizeof(*srv));
    srv->alloc = alloc;
    if (fs != nullptr) srv->fs = *fs;
    srv->readonly = readonly;
    srv->tx_cb = tx_cb;
    srv->tx_ctx = tx_ctx;
}

void rs_webdav_server_close_all(rs_webdav_server_t *srv) {
    if (srv == nullptr) return;
    for (size_t i = 0u; i < RS_WEBDAV_CLIENT_SLOTS; ++i) {
        if (srv->clients[i].active || srv->clients[i].hdr_buf != nullptr || srv->clients[i].put_handle != nullptr) {
            rs_webdav_client_reset(srv, &srv->clients[i]);
        }
    }
    memset(srv->refused, 0, sizeof(srv->refused));
}

void rs_webdav_server_destroy(rs_webdav_server_t *srv) {
    if (srv == nullptr) return;
    rs_webdav_server_close_all(srv);
    if (srv->tx_buf != nullptr && srv->alloc.free_fn != nullptr) {
        srv->alloc.free_fn(srv->alloc.ctx, srv->tx_buf);
        srv->tx_buf = nullptr;
    }
    if (srv->io_buf != nullptr && srv->alloc.free_fn != nullptr) {
        srv->alloc.free_fn(srv->alloc.ctx, srv->io_buf);
        srv->io_buf = nullptr;
    }
    memset(srv, 0, sizeof(*srv));
}

static rs_webdav_client_t *rs_find_client(rs_webdav_server_t *srv, int64_t cid) {
    for (size_t i = 0u; i < RS_WEBDAV_CLIENT_SLOTS; ++i) {
        if (srv->clients[i].active && srv->clients[i].client_id == cid) return &srv->clients[i];
    }
    return nullptr;
}

/* A slot for a new connection; nullptr when all are taken. Without hdr_buf (RS_WEBDAV_MAX_CLIENTS
 * are at work, or no memory) the connection can only be refused. */
static rs_webdav_client_t *rs_new_client(rs_webdav_server_t *srv, int64_t cid) {
    rs_webdav_client_t *c = nullptr;
    size_t working = 0u;
    for (size_t i = 0u; i < RS_WEBDAV_CLIENT_SLOTS; ++i) {
        if (!srv->clients[i].active) {
            if (c == nullptr) c = &srv->clients[i];
        } else if (!srv->clients[i].answered) {
            ++working;
        }
    }
    if (c == nullptr) return nullptr;
    memset(c, 0, sizeof(*c));
    c->active = true;
    c->client_id = cid;
    if (working < RS_WEBDAV_MAX_CLIENTS && proven_alloc_is_valid(srv->alloc)) {
        proven_result_mem_mut_t hmem = srv->alloc.alloc_fn(srv->alloc.ctx, RS_WEBDAV_HDR_MAX, 16u);
        if (proven_is_ok(hmem.err)) c->hdr_buf = hmem.value.ptr;
    }
    return c;
}

/* Index of a refused connection; RS_WEBDAV_REFUSED_IDS when it is not one. */
static size_t rs_find_refused(const rs_webdav_server_t *srv, int64_t cid) {
    size_t i = 0u;
    while (i < RS_WEBDAV_REFUSED_IDS && !(srv->refused[i].used && srv->refused[i].id == cid)) ++i;
    return i;
}

/* Counts `n` arrived bytes of the body. */
static void rs_webdav_body_came(rs_webdav_client_t *c, size_t n) {
    if (c->body_left == UINT64_MAX) return;
    c->body_left -= (n < c->body_left) ? (uint64_t)n : c->body_left;
}

static bool rs_find_crlfcrlf(const uint8_t *buf, size_t len, size_t *out_end) {
    for (size_t i = 0u; i + 4u <= len; ++i) {
        if (buf[i] == '\r' && buf[i + 1u] == '\n' && buf[i + 2u] == '\r' && buf[i + 3u] == '\n') {
            *out_end = i + 4u;
            return true;
        }
    }
    return false;
}

proven_err_t rs_webdav_server_on_frame(
    rs_webdav_server_t *srv,
    int64_t client_id,
    proven_mem_view_t payload) {
    if (srv == nullptr) return PROVEN_ERR_INVALID_ARG;
    const size_t refused = rs_find_refused(srv, client_id);
    if (payload.size == 0u) {
        if (refused < RS_WEBDAV_REFUSED_IDS) srv->refused[refused].used = false;
        rs_webdav_client_reset(srv, rs_find_client(srv, client_id));
        return PROVEN_OK;
    }
    if (payload.ptr == nullptr) return PROVEN_ERR_INVALID_ARG;

    rs_webdav_client_t *c = rs_find_client(srv, client_id);
    if (c == nullptr && refused == RS_WEBDAV_REFUSED_IDS) {
        c = rs_new_client(srv, client_id);
        if (c == nullptr) {
            srv->refused[srv->refused_next].used = true;
            srv->refused[srv->refused_next].id = client_id;
            srv->refused_next = (srv->refused_next + 1u) % RS_WEBDAV_REFUSED_IDS;
        }
    }
    if (c == nullptr) return rs_webdav_send_mux(srv, client_id, (proven_mem_view_t){ .ptr = nullptr, .size = 0u });

    if (c->answered) {
        rs_webdav_body_came(c, payload.size);
        return c->body_left == 0u ? rs_webdav_close_client(srv, c) : PROVEN_OK;
    }
    if (c->in_put) {
        rs_webdav_body_came(c, payload.size);
        return rs_webdav_feed_put_bytes(srv, c, payload.ptr, payload.size);
    }
    if (c->hdr_buf == nullptr) {
        c->body_left = UINT64_MAX;
        return rs_webdav_send_simple(srv, c, 503, "Service Unavailable", nullptr, "");
    }

    size_t space = RS_WEBDAV_HDR_MAX - c->hdr_len;
    size_t take = (payload.size <= space) ? payload.size : space;
    if (take > 0u) {
        memcpy(c->hdr_buf + c->hdr_len, payload.ptr, take);
        c->hdr_len += take;
    }
    const uint8_t *extra_ptr = payload.ptr + take;
    size_t extra_len = payload.size - take;

    size_t hdr_end = 0u;
    if (!rs_find_crlfcrlf(c->hdr_buf, c->hdr_len, &hdr_end)) {
        if (c->hdr_len >= RS_WEBDAV_HDR_MAX || extra_len > 0u) {
            c->body_left = UINT64_MAX;
            return rs_webdav_send_simple(srv, c, 431, "Request Header Fields Too Large", nullptr, "");
        }
        return PROVEN_OK;
    }

    if (rs_ascii_ci_eq_n((const char *)c->hdr_buf, "PUT ", 4u)) {
        return rs_webdav_dispatch_request(srv, c, hdr_end, extra_ptr, extra_len);
    }

    /* Any other method runs once its small body is in the buffer as well. */
    const char *hb = (const char *)c->hdr_buf;
    const char *nl = memchr(hb, '\n', hdr_end);
    size_t hstart = (size_t)(nl - hb) + 1u;   /* there is one: the headers end with it */
    uint64_t cl = 0u;
    int fcode = rs_webdav_check_framing(hb + hstart, hdr_end - hstart, false, nullptr, &cl, nullptr);
    if (fcode == 0 && (extra_len > 0u || cl > (uint64_t)(RS_WEBDAV_HDR_MAX - hdr_end))) fcode = 413;
    if (fcode != 0) {
        c->body_left = UINT64_MAX;
        return rs_webdav_send_framing_error(srv, c, fcode);
    }
    if (c->hdr_len - hdr_end < (size_t)cl) return PROVEN_OK;
    return rs_webdav_dispatch_request(srv, c, hdr_end, nullptr, 0u);
}

rs_share_state_t rs_share_state(
    bool cfg_enabled,
    const char *cfg_dir,
    bool connected,
    bool active_readonly) {
    if (connected) {
        return active_readonly ? RS_SHARE_ACTIVE_RO : RS_SHARE_ACTIVE_RW;
    }
    if (cfg_enabled && cfg_dir != nullptr && cfg_dir[0] != '\0') {
        return RS_SHARE_WAITING;
    }
    return RS_SHARE_OFF;
}

bool rs_share_reconnect_pending(
    bool connected,
    const char *active_dir,
    bool active_readonly,
    bool cfg_enabled,
    const char *cfg_dir,
    bool cfg_readonly) {
    if (!connected) return false;
    if (!cfg_enabled || cfg_dir == nullptr || cfg_dir[0] == '\0') return true;
    if (active_readonly != cfg_readonly) return true;
    return active_dir == nullptr || strcmp(active_dir, cfg_dir) != 0;
}
