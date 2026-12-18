/* SPDX-License-Identifier: MIT */
#include "rs_wg_conf.h"

#include "rs_wg_seal.h"

#include <stdio.h>

#include <string.h>

typedef struct { const uint8_t *p; size_t n; } sv_t;

static sv_t trim(sv_t s) {
    while (s.n && (s.p[0] == ' ' || s.p[0] == '\t' || s.p[0] == '\r')) { s.p++; s.n--; }
    while (s.n && (s.p[s.n - 1] == ' ' || s.p[s.n - 1] == '\t' || s.p[s.n - 1] == '\r')) s.n--;
    return s;
}

static bool ieq(sv_t s, const char *lit) {
    size_t n = strlen(lit);
    if (s.n != n) return false;
    for (size_t i = 0; i < n; ++i) {
        uint8_t a = s.p[i], b = (uint8_t)lit[i];
        if (a >= 'A' && a <= 'Z') a = (uint8_t)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (uint8_t)(b + 32);
        if (a != b) return false;
    }
    return true;
}

static void set_diag(rs_wg_conf_diag_t *d, size_t line, sv_t key) {
    if (!d) return;
    d->line = line;
    size_t n = key.n < sizeof d->key - 1 ? key.n : sizeof d->key - 1;
    for (size_t i = 0; i < n; ++i) d->key[i] = (key.p[i] >= 0x20 && key.p[i] < 0x7F) ? (char)key.p[i] : '?';
    d->key[n] = 0;
}

static bool parse_uint(sv_t s, uint32_t max, uint32_t *out) {
    if (s.n == 0 || s.n > 10) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < s.n; ++i) {
        if (s.p[i] < '0' || s.p[i] > '9') return false;
        v = v * 10u + (uint64_t)(s.p[i] - '0');
        if (v > max) return false;
    }
    *out = (uint32_t)v;
    return true;
}

static bool is_ipv6(sv_t s) { return memchr(s.p, ':', s.n) != nullptr; }

static bool parse_ipv4(sv_t s, uint32_t *out) {
    uint32_t ip = 0;
    size_t start = 0;
    int parts = 0;
    for (size_t i = 0; i <= s.n; ++i) {
        if (i < s.n && s.p[i] != '.') continue;
        sv_t part = { s.p + start, i - start };
        uint32_t v;
        if (parts == 4 || !parse_uint(part, 255, &v) || (part.n > 1 && part.p[0] == '0')) return false;
        ip = ip << 8 | v;
        parts++;
        start = i + 1;
    }
    if (parts != 4) return false;
    *out = ip;
    return true;
}

/* "a.b.c.d" or "a.b.c.d/n"; a missing prefix is /32. A route (AllowedIPs) is masked to its
 * network; an interface Address keeps its host part. */
static bool parse_cidr(sv_t s, bool mask, rs_wg_cidr_t *out) {
    const uint8_t *slash = memchr(s.p, '/', s.n);
    sv_t ip = s, pre = { nullptr, 0 };
    if (slash) { ip.n = (size_t)(slash - s.p); pre = (sv_t){ slash + 1, s.n - ip.n - 1 }; }
    uint32_t a, n = 32;
    if (!parse_ipv4(trim(ip), &a)) return false;
    if (slash && !parse_uint(trim(pre), 32, &n)) return false;
    out->ip = !mask ? a : n == 0 ? 0 : a & (0xFFFFFFFFu << (32 - n));
    out->prefix = (uint8_t)n;
    return true;
}

static bool parse_key(sv_t s, uint8_t key[RS_WG_KEY_LEN]) {
    uint8_t buf[48];
    proven_size_t got = 0;
    if (s.n != 44 || s.p[43] != '=') return false;          /* 32 bytes in padded Base64 */
    bool ok = proven_is_ok(proven_base64_decode((proven_mem_view_t){ .ptr = s.p, .size = s.n }, buf, sizeof buf, &got)) &&
              got == RS_WG_KEY_LEN;
    if (ok) memcpy(key, buf, RS_WG_KEY_LEN);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = buf, .size = sizeof buf });
    return ok;
}

/* host:port, [v6]:port. */
static bool parse_endpoint(sv_t s, rs_wg_conf_t *c) {
    if (s.n == 0) return false;
    sv_t host, port;
    if (s.p[0] == '[') {
        const uint8_t *close = memchr(s.p, ']', s.n);
        if (!close || (size_t)(close - s.p) + 1 >= s.n || close[1] != ':') return false;
        host = (sv_t){ s.p + 1, (size_t)(close - s.p) - 1 };
        port = (sv_t){ close + 2, s.n - (size_t)(close - s.p) - 2 };
    } else {
        const uint8_t *colon = nullptr;
        for (size_t i = s.n; i-- > 0;) if (s.p[i] == ':') { colon = s.p + i; break; }
        if (!colon) return false;
        host = (sv_t){ s.p, (size_t)(colon - s.p) };
        port = (sv_t){ colon + 1, s.n - host.n - 1 };
        if (memchr(host.p, ':', host.n)) return false;       /* IPv6 without brackets */
    }
    uint32_t p;
    if (host.n == 0 || host.n >= RS_WG_HOST_CAP || !parse_uint(port, 65535, &p) || p == 0) return false;
    for (size_t i = 0; i < host.n; ++i) {
        uint8_t ch = host.p[i];
        bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' ||
                  ch == '-' || ch == ':' || ch == '_';
        if (!ok) return false;
    }
    memcpy(c->endpoint_host, host.p, host.n);
    c->endpoint_host[host.n] = 0;
    c->endpoint_port = (uint16_t)p;
    return true;
}

typedef enum { LIST_ADDRESS, LIST_ALLOWED, LIST_DNS } list_kind_t;

/* Comma-separated list; IPv6 entries are counted and skipped. */
static proven_err_t parse_list(sv_t v, list_kind_t kind, rs_wg_conf_t *c, bool *took_address) {
    size_t start = 0;
    for (size_t i = 0; i <= v.n; ++i) {
        if (i < v.n && v.p[i] != ',') continue;
        sv_t item = trim((sv_t){ v.p + start, i - start });
        start = i + 1;
        if (item.n == 0) continue;
        if (is_ipv6(item)) { c->skipped_ipv6++; continue; }
        if (kind == LIST_DNS) {
            uint32_t ip;
            if (!parse_ipv4(item, &ip)) {
                bool name = true;                          /* a search domain: not used here */
                for (size_t k = 0; k < item.n && name; ++k) name = item.p[k] != '/';
                if (name) continue;
                return PROVEN_ERR_INVALID_FORMAT;
            }
            if (c->dns_count == RS_WG_MAX_DNS) return PROVEN_ERR_LIMIT;
            c->dns[c->dns_count++] = ip;
            continue;
        }
        rs_wg_cidr_t r;
        if (!parse_cidr(item, kind == LIST_ALLOWED, &r)) return PROVEN_ERR_INVALID_FORMAT;
        if (kind == LIST_ADDRESS) {
            if (!*took_address) { c->address = r; *took_address = true; }   /* the first IPv4 one */
        } else {
            if (c->allowed_count == RS_WG_MAX_ALLOWED) return PROVEN_ERR_LIMIT;
            c->allowed[c->allowed_count++] = r;
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_wg_conf_parse(proven_u8str_view_t text, rs_wg_conf_t *out, rs_wg_conf_diag_t *diag) {
    if (diag) *diag = (rs_wg_conf_diag_t){ 0 };
    if (!out || (!text.ptr && text.size)) return PROVEN_ERR_INVALID_ARG;
    memset(out, 0, sizeof *out);
    enum { SEC_NONE, SEC_IFACE, SEC_PEER } sec = SEC_NONE;
    int peers = 0;
    bool have_priv = false, have_addr = false, have_pub = false, have_ep = false, have_allowed = false;
    bool address_seen = false;
    proven_err_t err = PROVEN_OK;
    size_t line_no = 0, pos = 0;
    const uint8_t *t = (const uint8_t *)text.ptr;
    if (text.size >= 3 && t[0] == 0xEF && t[1] == 0xBB && t[2] == 0xBF) pos = 3;   /* UTF-8 BOM */
    while (pos < text.size && proven_is_ok(err)) {
        size_t end = pos;
        while (end < text.size && t[end] != '\n') end++;
        sv_t line = { t + pos, end - pos };
        pos = end + 1;
        line_no++;
        const uint8_t *hash = memchr(line.p, '#', line.n);
        if (hash) line.n = (size_t)(hash - line.p);
        line = trim(line);
        if (line.n == 0) continue;
        if (line.p[0] == '[') {
            if (line.p[line.n - 1] != ']') { err = PROVEN_ERR_INVALID_FORMAT; set_diag(diag, line_no, line); break; }
            sv_t name = trim((sv_t){ line.p + 1, line.n - 2 });
            if (ieq(name, "Interface")) sec = SEC_IFACE;
            else if (ieq(name, "Peer")) {
                sec = SEC_PEER;
                if (++peers > 1) { err = PROVEN_ERR_UNSUPPORTED; set_diag(diag, line_no, name); break; }
            } else { err = PROVEN_ERR_INVALID_FORMAT; set_diag(diag, line_no, name); break; }
            continue;
        }
        const uint8_t *eq = memchr(line.p, '=', line.n);
        if (!eq || sec == SEC_NONE) { err = PROVEN_ERR_INVALID_FORMAT; set_diag(diag, line_no, line.n > 0 && eq ? (sv_t){ line.p, (size_t)(eq - line.p) } : (sv_t){ (const uint8_t *)"", 0 }); break; }
        sv_t key = trim((sv_t){ line.p, (size_t)(eq - line.p) });
        sv_t val = trim((sv_t){ eq + 1, line.n - (size_t)(eq - line.p) - 1 });
        bool bad = false;
        if (sec == SEC_IFACE) {
            if (ieq(key, "PrivateKey")) { bad = !parse_key(val, out->private_key); have_priv = !bad; }
            else if (ieq(key, "Address")) {
                err = parse_list(val, LIST_ADDRESS, out, &address_seen);
                if (proven_is_ok(err) && !address_seen) err = PROVEN_ERR_UNSUPPORTED;   /* IPv6 only */
                have_addr = address_seen;
            } else if (ieq(key, "MTU")) {
                uint32_t m;
                bad = !parse_uint(val, 65535, &m) || m < 576 || m > 1500;
                if (!bad) out->mtu = (uint16_t)m;
            } else if (ieq(key, "DNS")) err = parse_list(val, LIST_DNS, out, nullptr);
            else if (ieq(key, "ListenPort") || ieq(key, "Table") || ieq(key, "PreUp") || ieq(key, "PostUp") ||
                     ieq(key, "PreDown") || ieq(key, "PostDown") || ieq(key, "SaveConfig") || ieq(key, "FwMark"))
                out->ignored_keys++;
            else bad = true;
        } else {
            if (ieq(key, "PublicKey")) { bad = !parse_key(val, out->peer_public_key); have_pub = !bad; }
            else if (ieq(key, "PresharedKey")) { bad = !parse_key(val, out->preshared_key); out->has_preshared_key = !bad; }
            else if (ieq(key, "Endpoint")) { bad = !parse_endpoint(val, out); have_ep = !bad; }
            else if (ieq(key, "AllowedIPs")) { err = parse_list(val, LIST_ALLOWED, out, nullptr); have_allowed = out->allowed_count > 0; }
            else if (ieq(key, "PersistentKeepalive")) {
                uint32_t k = 0;
                if (ieq(val, "off")) k = 0;
                else bad = !parse_uint(val, 65535, &k);
                out->persistent_keepalive = (uint16_t)k;
            } else bad = true;
        }
        if (bad) err = PROVEN_ERR_INVALID_FORMAT;
        if (!proven_is_ok(err)) set_diag(diag, line_no, key);
    }
    if (proven_is_ok(err)) {
        const char *missing = !have_priv ? "PrivateKey" : !have_addr ? "Address" : !have_pub ? "PublicKey"
                            : !have_ep ? "Endpoint" : !have_allowed ? "AllowedIPs" : nullptr;
        if (missing) { err = PROVEN_ERR_NOT_FOUND; set_diag(diag, 0, (sv_t){ (const uint8_t *)missing, strlen(missing) }); }
    }
    if (!proven_is_ok(err)) { rs_wg_conf_wipe(out); return err; }
    if (out->mtu == 0) out->mtu = RS_WG_DEFAULT_MTU;
    return PROVEN_OK;
}

bool rs_wg_conf_allows(const rs_wg_conf_t *c, uint32_t ip) {
    if (!c) return false;
    for (size_t i = 0; i < c->allowed_count; ++i) {
        uint8_t n = c->allowed[i].prefix;
        uint32_t mask = n == 0 ? 0 : 0xFFFFFFFFu << (32 - n);
        if ((ip & mask) == c->allowed[i].ip) return true;
    }
    return false;
}

void rs_wg_conf_wipe(rs_wg_conf_t *c) {
    if (c) proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)c, .size = sizeof *c });
}

typedef struct { char *p; size_t cap, n; bool over; } wbuf_t;

static void w_str(wbuf_t *w, const char *s) {
    size_t n = strlen(s);
    if (w->over || w->n + n + 1 > w->cap) { w->over = true; return; }
    memcpy(w->p + w->n, s, n);
    w->n += n;
    w->p[w->n] = 0;
}

static void w_key(wbuf_t *w, const char *name, const uint8_t key[RS_WG_KEY_LEN]) {
    char b64[48];
    proven_size_t n = 0;
    if (!proven_is_ok(proven_base64_encode((proven_mem_view_t){ .ptr = key, .size = RS_WG_KEY_LEN },
                                           (proven_byte_t *)b64, sizeof b64 - 1, &n))) { w->over = true; return; }
    b64[n] = 0;
    w_str(w, name); w_str(w, " = "); w_str(w, b64); w_str(w, "\n");
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)b64, .size = sizeof b64 });
}

static void w_ip(wbuf_t *w, uint32_t ip, int prefix) {
    char b[40];
    if (prefix >= 0) snprintf(b, sizeof b, "%u.%u.%u.%u/%d", ip >> 24, (ip >> 16) & 255u, (ip >> 8) & 255u, ip & 255u, prefix);
    else snprintf(b, sizeof b, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255u, (ip >> 8) & 255u, ip & 255u);
    w_str(w, b);
}

proven_err_t rs_wg_conf_format(const rs_wg_conf_t *c, char *out, size_t cap, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!c || !out || cap == 0) return PROVEN_ERR_INVALID_ARG;
    out[0] = 0;
    wbuf_t w = { .p = out, .cap = cap };
    char num[16];
    w_str(&w, "[Interface]\n");
    w_key(&w, "PrivateKey", c->private_key);
    w_str(&w, "Address = "); w_ip(&w, c->address.ip, c->address.prefix); w_str(&w, "\n");
    snprintf(num, sizeof num, "%u", (unsigned)c->mtu);
    w_str(&w, "MTU = "); w_str(&w, num); w_str(&w, "\n");
    if (c->dns_count) {
        w_str(&w, "DNS = ");
        for (size_t i = 0; i < c->dns_count; ++i) { if (i) w_str(&w, ", "); w_ip(&w, c->dns[i], -1); }
        w_str(&w, "\n");
    }
    w_str(&w, "[Peer]\n");
    w_key(&w, "PublicKey", c->peer_public_key);
    if (c->has_preshared_key) w_key(&w, "PresharedKey", c->preshared_key);
    bool v6 = memchr(c->endpoint_host, ':', strlen(c->endpoint_host)) != nullptr;
    snprintf(num, sizeof num, "%u", (unsigned)c->endpoint_port);
    w_str(&w, "Endpoint = "); w_str(&w, v6 ? "[" : ""); w_str(&w, c->endpoint_host); w_str(&w, v6 ? "]:" : ":");
    w_str(&w, num); w_str(&w, "\n");
    w_str(&w, "AllowedIPs = ");
    for (size_t i = 0; i < c->allowed_count; ++i) { if (i) w_str(&w, ", "); w_ip(&w, c->allowed[i].ip, c->allowed[i].prefix); }
    w_str(&w, "\n");
    if (c->persistent_keepalive) {
        snprintf(num, sizeof num, "%u", (unsigned)c->persistent_keepalive);
        w_str(&w, "PersistentKeepalive = "); w_str(&w, num); w_str(&w, "\n");
    }
    if (w.over) { proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)out, .size = cap }); return PROVEN_ERR_OUT_OF_BOUNDS; }
    if (out_len) *out_len = w.n;
    return PROVEN_OK;
}

proven_err_t rs_wg_conf_seal_pw(proven_allocator_t alloc, proven_u8str_view_t text, proven_mem_view_t pw,
                              char *sealed, size_t cap, rs_wg_conf_diag_t *diag) {
    if (!sealed || cap == 0) return PROVEN_ERR_INVALID_ARG;
    sealed[0] = 0;
    rs_wg_conf_t c;
    proven_err_t err = rs_wg_conf_parse(text, &c, diag);
    if (!proven_is_ok(err)) return err;
    char canon[RS_WG_PLAIN_CAP];
    size_t n = 0;
    err = rs_wg_conf_format(&c, canon, sizeof canon, &n);
    rs_wg_conf_wipe(&c);
    if (proven_is_ok(err)) err = rs_wg_seal_pw(alloc, pw, (proven_mem_view_t){ .ptr = (const proven_byte_t *)canon, .size = n }, sealed, cap);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)canon, .size = sizeof canon });
    return err;
}

proven_err_t rs_wg_conf_unseal_pw(proven_allocator_t alloc, const char *sealed, proven_mem_view_t pw,
                                  rs_wg_conf_t *out, rs_wg_conf_diag_t *diag) {
    if (diag) *diag = (rs_wg_conf_diag_t){ 0 };
    if (!out) return PROVEN_ERR_INVALID_ARG;
    memset(out, 0, sizeof *out);
    uint8_t text[RS_WG_PLAIN_CAP];
    size_t n = 0;
    proven_err_t err = rs_wg_open_pw(alloc, sealed, pw, text, sizeof text, &n);
    if (proven_is_ok(err)) err = rs_wg_conf_parse((proven_u8str_view_t){ .ptr = text, .size = n }, out, diag);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = text, .size = sizeof text });
    return err;
}
