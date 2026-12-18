/* SPDX-License-Identifier: MIT */
/* rs_wg_conf: the WireGuard .conf reader (plan wg-tunnel P4). Keys here are test patterns. */
#include "test_wg_conf.h"

#include "rs_profiles.h"
#include "rs_settings.h"
#include "rs_wg_conf.h"
#include "rs_wg_seal.h"
#include "test_wg_seal_kat.h"

#include <stdio.h>
#include <string.h>

#define WC_ASSERT(expr)                                                            \
    do {                                                                           \
        if (!(expr)) {                                                             \
            fprintf(stderr, "test_wg_conf: assertion failed at %s:%d: %s\n",       \
                    __FILE__, __LINE__, #expr);                                    \
            return 1;                                                              \
        }                                                                          \
    } while (0)

#define K_SEQ  "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="   /* bytes 0..31 */
#define K_A5   "paWlpaWlpaWlpaWlpaWlpaWlpaWlpaWlpaWlpaWlpaU="   /* 0xA5 x 32 */
#define K_3C   "PDw8PDw8PDw8PDw8PDw8PDw8PDw8PDw8PDw8PDw8PDw="   /* 0x3C x 32 */
#define K_31   "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHg=="   /* 31 bytes */

static proven_err_t parse(const char *s, rs_wg_conf_t *c, rs_wg_conf_diag_t *d) {
    return rs_wg_conf_parse((proven_u8str_view_t){ .ptr = (const proven_u8 *)s, .size = strlen(s) }, c, d);
}

static bool all_zero(const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; ++i) if (b[i]) return false;
    return true;
}

static int test_full(void) {
    const char *conf =
        "\xEF\xBB\xBF# exported by a router\r\n"
        "[Interface]\r\n"
        "PrivateKey = " K_SEQ "\r\n"
        "Address = fd00::2/128, 10.8.0.2/24 , 10.9.0.2/32\r\n"
        "ListenPort = 51820\r\n"
        "PostUp = iptables -A FORWARD -j ACCEPT   # never run\r\n"
        "DNS = 10.8.0.1, fd00::1, lan.example\r\n"
        "MTU = 1280\r\n"
        "\r\n"
        "[Peer]\r\n"
        "PublicKey=" K_A5 "\r\n"
        "PresharedKey = " K_3C "\r\n"
        "AllowedIPs = 10.8.0.9/24, 192.168.50.7, ::/0\r\n"
        "Endpoint = vpn.example.org:51820\r\n"
        "PersistentKeepalive = 25\r\n";
    rs_wg_conf_t c;
    rs_wg_conf_diag_t d;
    WC_ASSERT(parse(conf, &c, &d) == PROVEN_OK);
    WC_ASSERT(c.private_key[0] == 0 && c.private_key[31] == 31);
    WC_ASSERT(c.peer_public_key[0] == 0xA5 && c.preshared_key[17] == 0x3C && c.has_preshared_key);
    WC_ASSERT(c.address.ip == 0x0A080002u && c.address.prefix == 24);   /* first IPv4, host part kept */
    WC_ASSERT(c.mtu == 1280 && c.dns_count == 1 && c.dns[0] == 0x0A080001u);
    WC_ASSERT(strcmp(c.endpoint_host, "vpn.example.org") == 0 && c.endpoint_port == 51820);
    WC_ASSERT(c.allowed_count == 2 && c.persistent_keepalive == 25);
    WC_ASSERT(c.allowed[0].ip == 0x0A080000u && c.allowed[0].prefix == 24 && c.allowed[1].ip == 0xC0A83207u);
    WC_ASSERT(c.ignored_keys == 2 && c.skipped_ipv6 == 3);
    WC_ASSERT(rs_wg_conf_allows(&c, 0x0A080063u) && rs_wg_conf_allows(&c, 0xC0A83207u));
    WC_ASSERT(!rs_wg_conf_allows(&c, 0xC0A83208u) && !rs_wg_conf_allows(&c, 0x0A090001u));
    rs_wg_conf_wipe(&c);
    WC_ASSERT(all_zero(&c, sizeof c));

    /* minimal: defaults, bracketed endpoint, keepalive off, 0.0.0.0/0 */
    const char *min =
        "[Interface]\nPrivateKey=" K_SEQ "\nAddress=10.0.0.2\n[Peer]\nPublicKey=" K_A5
        "\nEndpoint=[2001:db8::1]:443\nAllowedIPs=0.0.0.0/0\nPersistentKeepalive = off\n";
    WC_ASSERT(parse(min, &c, &d) == PROVEN_OK);
    WC_ASSERT(c.mtu == RS_WG_DEFAULT_MTU && c.address.prefix == 32 && !c.has_preshared_key);
    WC_ASSERT(strcmp(c.endpoint_host, "2001:db8::1") == 0 && c.endpoint_port == 443);
    WC_ASSERT(rs_wg_conf_allows(&c, 0x01020304u) && c.persistent_keepalive == 0);
    rs_wg_conf_wipe(&c);
    return 0;
}

typedef struct { const char *conf; proven_err_t err; size_t line; const char *key; } bad_t;

static int test_rejects(void) {
#define IF "[Interface]\nPrivateKey=" K_SEQ "\nAddress=10.0.0.2/32\n"
#define PEER "[Peer]\nPublicKey=" K_A5 "\nEndpoint=192.0.2.1:51820\nAllowedIPs=10.0.0.0/24\n"
    static const bad_t cases[] = {
        { IF PEER "[Peer]\nPublicKey=" K_3C "\n", PROVEN_ERR_UNSUPPORTED, 8, "Peer" },
        { IF "Wobble = 1\n" PEER, PROVEN_ERR_INVALID_FORMAT, 4, "Wobble" },
        { "[Interface]\nPrivateKey=" K_31 "\nAddress=10.0.0.2\n" PEER, PROVEN_ERR_INVALID_FORMAT, 2, "PrivateKey" },
        { "[Interface]\nPrivateKey=" K_SEQ "x\nAddress=10.0.0.2\n" PEER, PROVEN_ERR_INVALID_FORMAT, 2, "PrivateKey" },
        { "[Interface]\nPrivateKey=" K_SEQ "\nAddress=10.0.0.256\n" PEER, PROVEN_ERR_INVALID_FORMAT, 3, "Address" },
        { "[Interface]\nPrivateKey=" K_SEQ "\nAddress=10.0.0.2/33\n" PEER, PROVEN_ERR_INVALID_FORMAT, 3, "Address" },
        { "[Interface]\nPrivateKey=" K_SEQ "\nAddress=fd00::2/128\n" PEER, PROVEN_ERR_UNSUPPORTED, 3, "Address" },
        { IF "MTU=9000\n" PEER, PROVEN_ERR_INVALID_FORMAT, 4, "MTU" },
        { IF "[Peer]\nPublicKey=" K_A5 "\nEndpoint=192.0.2.1\nAllowedIPs=10.0.0.0/24\n", PROVEN_ERR_INVALID_FORMAT, 6, "Endpoint" },
        { IF "[Peer]\nPublicKey=" K_A5 "\nEndpoint=192.0.2.1:0\nAllowedIPs=10.0.0.0/24\n", PROVEN_ERR_INVALID_FORMAT, 6, "Endpoint" },
        { IF "[Peer]\nPublicKey=" K_A5 "\nEndpoint=2001:db8::1:51820\nAllowedIPs=10.0.0.0/24\n", PROVEN_ERR_INVALID_FORMAT, 6, "Endpoint" },
        { IF "[Peer]\nPublicKey=" K_A5 "\nEndpoint=bad host:1\nAllowedIPs=10.0.0.0/24\n", PROVEN_ERR_INVALID_FORMAT, 6, "Endpoint" },
        { IF "[Peer]\nPublicKey=" K_A5 "\nEndpoint=192.0.2.1:1\n", PROVEN_ERR_NOT_FOUND, 0, "AllowedIPs" },
        { IF "[Peer]\nEndpoint=192.0.2.1:1\nAllowedIPs=10.0.0.0/24\n", PROVEN_ERR_NOT_FOUND, 0, "PublicKey" },
        { "[Interface]\nAddress=10.0.0.2\n" PEER, PROVEN_ERR_NOT_FOUND, 0, "PrivateKey" },
        { "PrivateKey=" K_SEQ "\n", PROVEN_ERR_INVALID_FORMAT, 1, "PrivateKey" },
        { "[Interface\n", PROVEN_ERR_INVALID_FORMAT, 1, "[Interface" },
        { "[Wat]\n", PROVEN_ERR_INVALID_FORMAT, 1, "Wat" },
        { IF "just text\n" PEER, PROVEN_ERR_INVALID_FORMAT, 4, "" },
        { "", PROVEN_ERR_NOT_FOUND, 0, "PrivateKey" },
    };
#undef IF
#undef PEER
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        rs_wg_conf_t c;
        rs_wg_conf_diag_t d;
        proven_err_t e = parse(cases[i].conf, &c, &d);
        if (e != cases[i].err || d.line != cases[i].line || strcmp(d.key, cases[i].key) != 0) {
            fprintf(stderr, "test_wg_conf: case %zu: err %d line %zu key '%s'\n", i, (int)e, d.line, d.key);
            return 1;
        }
        WC_ASSERT(all_zero(&c, sizeof c));                /* nothing left behind on error */
    }
    /* a value never appears in the diagnostics */
    rs_wg_conf_t c;
    rs_wg_conf_diag_t d;
    WC_ASSERT(parse("[Interface]\nPrivateKey = " K_31 "\n", &c, &d) == PROVEN_ERR_INVALID_FORMAT);
    WC_ASSERT(strstr(d.key, "AAEC") == nullptr && strcmp(d.key, "PrivateKey") == 0);
    return 0;
}

static int test_format_roundtrip(void) {
    const char *conf =
        "[Interface]\nPrivateKey=" K_SEQ "\nAddress=10.8.0.2/24\nDNS=10.8.0.1,10.8.0.53\n"
        "[Peer]\nPublicKey=" K_A5 "\nPresharedKey=" K_3C "\nEndpoint=[2001:db8::1]:51820\n"
        "AllowedIPs=10.8.0.0/24,192.168.50.7/32\nPersistentKeepalive=25\n";
    rs_wg_conf_t a, b;
    rs_wg_conf_diag_t d;
    WC_ASSERT(parse(conf, &a, &d) == PROVEN_OK);
    char text[1536];
    size_t n = 0;
    WC_ASSERT(rs_wg_conf_format(&a, text, sizeof text, &n) == PROVEN_OK && n == strlen(text) && n < 512);
    WC_ASSERT(strstr(text, "PostUp") == nullptr && strstr(text, "#") == nullptr);
    WC_ASSERT(parse(text, &b, &d) == PROVEN_OK);
    WC_ASSERT(memcmp(&a, &b, sizeof a) == 0);
    char small[64];
    WC_ASSERT(rs_wg_conf_format(&a, small, sizeof small, &n) == PROVEN_ERR_OUT_OF_BOUNDS && all_zero(small, sizeof small));
    rs_wg_conf_wipe(&a);
    rs_wg_conf_wipe(&b);
    return 0;
}

static int test_profile_and_seal(void) {
    /* the sealed text is stored and read back as is: the $-form (D14) and the old Base64 */
    rs_profile_list_t list;
    rs_profile_list_init(&list);
    rs_profile_t p = { .name = "lab", .host = "10.8.0.20", .port = 5900, .use_tls = true };
    snprintf(p.wg_conf_sealed, sizeof p.wg_conf_sealed, "%s", k_seal_kat[0].sealed);
    WC_ASSERT(rs_profile_list_add_or_update(&list, &p) == PROVEN_OK);
    rs_profile_t q = { .name = "plain", .host = "vm.example", .port = 5901 };
    snprintf(q.wg_conf_sealed, sizeof q.wg_conf_sealed, "AQID+/AAAA==");
    WC_ASSERT(rs_profile_list_add_or_update(&list, &q) == PROVEN_OK);
    proven_allocator_t a = proven_heap_allocator();
    proven_u8str_t text = { 0 };
    WC_ASSERT(rs_profiles_format(&list, a, &text) == PROVEN_OK);
    proven_u8str_view_t tv = proven_u8str_as_view(&text);
    WC_ASSERT(proven_u8str_view_find(tv, 0u, PROVEN_LIT("wg_conf_sealed=$rswg1$argon2id$v=19,m=65536,t=10,p=1$")) != PROVEN_INDEX_NOT_FOUND);
    rs_profile_list_t back;
    WC_ASSERT(rs_profiles_parse(&back, tv) == PROVEN_OK && back.count == 2);
    WC_ASSERT(strcmp(back.items[0].wg_conf_sealed, k_seal_kat[0].sealed) == 0);
    WC_ASSERT(strcmp(back.items[1].wg_conf_sealed, "AQID+/AAAA==") == 0);
    proven_u8str_destroy(a, &text);
    snprintf(p.wg_conf_sealed, sizeof p.wg_conf_sealed, "[Interface]");
    WC_ASSERT(rs_profile_validate(&p) == PROVEN_ERR_INVALID_ARG);
    snprintf(p.wg_conf_sealed, sizeof p.wg_conf_sealed, "$rswg1$a b");
    WC_ASSERT(rs_profile_validate(&p) == PROVEN_ERR_INVALID_ARG);
    snprintf(p.wg_conf_sealed, sizeof p.wg_conf_sealed, "AQ,ID");          /* the $-only characters */
    WC_ASSERT(rs_profile_validate(&p) == PROVEN_ERR_INVALID_ARG);

    /* a bad .conf is refused before any password work; nothing is written */
    char sealed[RS_PROFILE_WG_CAP];
    rs_wg_conf_diag_t d;
    sealed[0] = 'x';
    WC_ASSERT(rs_wg_conf_seal_pw(a, PROVEN_LIT("[Interface]\nPrivateKey=x\n"), (proven_mem_view_t){ .ptr = (const proven_byte_t *)"pw", .size = 2 },
                                 sealed, sizeof sealed, &d) == PROVEN_ERR_INVALID_FORMAT && sealed[0] == 0);
    return 0;
}

/* The stored form against independent code (tests/wg_ref/gen_seal_kat.py). */
static long g_default_kdf_ms = -1;

static int test_seal_kat(void) {
    rs_wg_conf_t c;
    rs_wg_conf_diag_t d;
    char canon[RS_WG_PLAIN_CAP];
    size_t n = 0;
    WC_ASSERT(parse(k_seal_plain, &c, &d) == PROVEN_OK);              /* the vectors hold a canonical text */
    WC_ASSERT(rs_wg_conf_format(&c, canon, sizeof canon, &n) == PROVEN_OK && n == strlen(k_seal_plain) &&
              memcmp(canon, k_seal_plain, n) == 0);
    rs_wg_conf_wipe(&c);
    proven_mem_view_t plain = { .ptr = (const proven_byte_t *)k_seal_plain, .size = strlen(k_seal_plain) };
    for (size_t i = 0; i < sizeof k_seal_kat / sizeof k_seal_kat[0]; ++i) {
        const seal_kat_t *k = &k_seal_kat[i];
        rs_wg_seal_params_t prm = { .kdf = RS_WG_KDF_ARGON2ID, .m_kib = k->m_kib, .t = k->t, .p = k->p,
                                    .cipher = RS_WG_CIPHER_XCHACHA20_POLY1305 };
        char out[RS_PROFILE_WG_CAP];
        WC_ASSERT(rs_wg_seal_with_key(&prm, k->salt, k->nonce, k->key, plain, out, sizeof out) == PROVEN_OK);
        WC_ASSERT(strcmp(out, k->sealed) == 0);
        uint8_t back[RS_WG_PLAIN_CAP];
        size_t bl = 0;
        WC_ASSERT(rs_wg_open_with_key(k->sealed, k->key, back, sizeof back, &bl) == PROVEN_OK);
        WC_ASSERT(bl == plain.size && memcmp(back, plain.ptr, bl) == 0);
        rs_wg_seal_params_t got;
        uint8_t salt[RS_WG_SALT_LEN];
        WC_ASSERT(rs_wg_sealed_params(k->sealed, &got, salt, nullptr, 0) == PROVEN_OK);
        WC_ASSERT(memcmp(&got, &prm, sizeof got) == 0 && memcmp(salt, k->salt, sizeof salt) == 0);
        WC_ASSERT(rs_wg_sealed_kind(k->sealed, nullptr, 0) == RS_WG_SEALED_PASSWORD);

        /* the KDF seam: Argon2id from proven, or a clear "not yet" */
        uint8_t key[RS_WG_SEAL_KEY_LEN];
        proven_mem_view_t pw = { .ptr = (const proven_byte_t *)k->pw, .size = strlen(k->pw) };
        proven_time_t t0 = proven_time_monotonic_now();
        proven_err_t e = rs_wg_kdf(proven_heap_allocator(), &prm, pw, k->salt, key);
        if (i == 0) {   /* the default an import writes: how long Connect waits for the key */
            g_default_kdf_ms = (long)((proven_time_monotonic_now() - t0) / 1000000);
        }
#if RS_WG_ARGON2ID_AVAILABLE
        WC_ASSERT(e == PROVEN_OK && memcmp(key, k->key, sizeof key) == 0);
        WC_ASSERT(rs_wg_open_pw(proven_heap_allocator(), k->sealed, pw, back, sizeof back, &bl) == PROVEN_OK &&
                  bl == plain.size && memcmp(back, plain.ptr, bl) == 0);
        WC_ASSERT(rs_wg_open_pw(proven_heap_allocator(), k->sealed, (proven_mem_view_t){ .ptr = (const proven_byte_t *)"wrong", .size = 5 },
                                back, sizeof back, &bl) == PROVEN_ERR_UNTRUSTED && all_zero(back, sizeof back));
#else
        WC_ASSERT(e == PROVEN_ERR_UNSUPPORTED && all_zero(key, sizeof key));
        WC_ASSERT(rs_wg_open_pw(proven_heap_allocator(), k->sealed, pw, back, sizeof back, &bl) == PROVEN_ERR_UNSUPPORTED && bl == 0);
#endif
        proven_mem_wipe((proven_mem_mut_t){ .ptr = back, .size = sizeof back });
    }
    return 0;
}

/* Every changed character, a wrong key, names, bounds, non-canonical text, truncation. */
static int test_seal_rejects(void) {
    const seal_kat_t *k = &k_seal_kat[1];
    const size_t len = strlen(k->sealed);
    char v[RS_PROFILE_WG_CAP];
    uint8_t out[RS_WG_PLAIN_CAP];
    size_t ol = 0;
    for (size_t i = 0; i < len; ++i) {
        memcpy(v, k->sealed, len + 1);
        v[i] = v[i] == 'A' ? 'B' : 'A';
        memset(out, 0x77, sizeof out);
        WC_ASSERT(rs_wg_open_with_key(v, k->key, out, sizeof out, &ol) != PROVEN_OK && ol == 0);
    }
    uint8_t bad_key[RS_WG_SEAL_KEY_LEN];
    memcpy(bad_key, k->key, sizeof bad_key);
    bad_key[5] ^= 1u;
    memset(out, 0x77, sizeof out);
    WC_ASSERT(rs_wg_open_with_key(k->sealed, bad_key, out, sizeof out, &ol) == PROVEN_ERR_UNTRUSTED && all_zero(out, sizeof out));
    WC_ASSERT(rs_wg_open_with_key(k->sealed, k->key, out, 10, &ol) == PROVEN_ERR_OUT_OF_BOUNDS);

    const char *tail = strstr(k->sealed, "$xchacha20-poly1305$");          /* the salt, nonce and ciphertext */
    WC_ASSERT(tail != nullptr);
    static const struct { const char *head; rs_wg_sealed_kind_t kind; proven_err_t err; const char *name; } cases[] = {
        { "$rswg1$argon2id$v=19,m=8192,t=1,p=1", RS_WG_SEALED_PASSWORD, PROVEN_OK, "" },
        { "$rswg1$scrypt$v=19,m=8192,t=1,p=1", RS_WG_SEALED_NEWER, PROVEN_ERR_UNSUPPORTED, "scrypt" },
        { "$rswg1$Argon2id$v=19,m=8192,t=1,p=1", RS_WG_SEALED_NEWER, PROVEN_ERR_UNSUPPORTED, "?rgon2id" },
        { "$rswg1$argon2id$v=20,m=8192,t=1,p=1", RS_WG_SEALED_NEWER, PROVEN_ERR_UNSUPPORTED, "v=20" },
        { "$rswg2$argon2id$v=19,m=8192,t=1,p=1", RS_WG_SEALED_NEWER, PROVEN_ERR_UNSUPPORTED, "rswg2" },
        { "$rswg1$argon2id$v=19,m=4096,t=1,p=1", RS_WG_SEALED_BAD, PROVEN_ERR_LIMIT, "" },
        { "$rswg1$argon2id$v=19,m=1048577,t=1,p=1", RS_WG_SEALED_BAD, PROVEN_ERR_LIMIT, "" },
        { "$rswg1$argon2id$v=19,m=8192,t=0,p=1", RS_WG_SEALED_BAD, PROVEN_ERR_LIMIT, "" },
        { "$rswg1$argon2id$v=19,m=8192,t=11,p=1", RS_WG_SEALED_BAD, PROVEN_ERR_LIMIT, "" },
        { "$rswg1$argon2id$v=19,m=8192,t=1,p=0", RS_WG_SEALED_BAD, PROVEN_ERR_LIMIT, "" },
        { "$rswg1$argon2id$v=19,m=8192,t=1,p=5", RS_WG_SEALED_BAD, PROVEN_ERR_LIMIT, "" },
        { "$rswg1$argon2id$v=19,m=08192,t=1,p=1", RS_WG_SEALED_BAD, PROVEN_ERR_INVALID_FORMAT, "" },
        { "$rswg1$argon2id$v=19,t=1,m=8192,p=1", RS_WG_SEALED_BAD, PROVEN_ERR_INVALID_FORMAT, "" },
        { "$rswg1$argon2id$v=19,m=8192,t=1,p=1,x=1", RS_WG_SEALED_BAD, PROVEN_ERR_INVALID_FORMAT, "" },
        { "$rswg1$argon2id$v=19,m=99999999999,t=1,p=1", RS_WG_SEALED_BAD, PROVEN_ERR_INVALID_FORMAT, "" },
        { "$rswg1$argon2id$v=19,m=8192,t=1", RS_WG_SEALED_BAD, PROVEN_ERR_INVALID_FORMAT, "" },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        snprintf(v, sizeof v, "%s%s", cases[i].head, tail);
        char name[RS_WG_NAME_CAP];
        WC_ASSERT(rs_wg_sealed_kind(v, name, sizeof name) == cases[i].kind && strcmp(name, cases[i].name) == 0);
        rs_wg_seal_params_t prm;
        uint8_t salt[RS_WG_SALT_LEN];
        WC_ASSERT(rs_wg_sealed_params(v, &prm, salt, nullptr, 0) == cases[i].err);
        /* the header is in the AAD: even an accepted rewrite of it does not open */
        if (i > 0) WC_ASSERT(rs_wg_open_with_key(v, k->key, out, sizeof out, &ol) != PROVEN_OK);
    }

    /* Base64: padding, the URL alphabet, spare bits, truncation, an extra field */
    const char *salt_b64 = "WlpaWlpaWlpaWlpaWlpaWg";
    char edited[RS_PROFILE_WG_CAP];
    static const char *const salt_alts[] = { "WlpaWlpaWlpaWlpaWlpaWg==", "WlpaWlpaWlpaWlpaWlpaWh", "WlpaWlpaWlpaWlpaWlpaW", "WlpaWlpaWlpaWlpaWlpa-g" };
    for (size_t i = 0; i < sizeof salt_alts / sizeof salt_alts[0]; ++i) {
        const char *at = strstr(k->sealed, salt_b64);
        WC_ASSERT(at != nullptr);
        snprintf(edited, sizeof edited, "%.*s%s%s", (int)(at - k->sealed), k->sealed, salt_alts[i], at + strlen(salt_b64));
        WC_ASSERT(rs_wg_sealed_kind(edited, nullptr, 0) == RS_WG_SEALED_BAD);
    }
    memcpy(v, k->sealed, len + 1);
    v[len - 1] = 0;
    WC_ASSERT(rs_wg_open_with_key(v, k->key, out, sizeof out, &ol) != PROVEN_OK);
    snprintf(v, sizeof v, "%s$AAAA", k->sealed);
    WC_ASSERT(rs_wg_sealed_kind(v, nullptr, 0) == RS_WG_SEALED_BAD);
    snprintf(v, sizeof v, "%.*s", (int)(strrchr(k->sealed, '$') - k->sealed + 1), k->sealed);
    WC_ASSERT(rs_wg_sealed_kind(v, nullptr, 0) == RS_WG_SEALED_BAD);
    snprintf(v, sizeof v, "%.*sAAAAAAAAAAAAAAAAAAAA", (int)(strrchr(k->sealed, '$') - k->sealed + 1), k->sealed);
    WC_ASSERT(rs_wg_open_with_key(v, k->key, out, sizeof out, &ol) == PROVEN_ERR_INVALID_FORMAT);  /* shorter than a tag */

    WC_ASSERT(rs_wg_sealed_kind("", nullptr, 0) == RS_WG_SEALED_NONE);
    WC_ASSERT(rs_wg_sealed_kind("AQID+/AAAA==", nullptr, 0) == RS_WG_SEALED_OLD);  /* the DPAPI test build */
    WC_ASSERT(rs_wg_sealed_kind("$foo$bar", nullptr, 0) == RS_WG_SEALED_BAD);
    /* a later format is "newer" whatever its shape, never "damaged" */
    char name[RS_WG_NAME_CAP];
    WC_ASSERT(rs_wg_sealed_kind("$rswg2$a$b$c$d$e$f$g$h$i", name, sizeof name) == RS_WG_SEALED_NEWER && strcmp(name, "rswg2") == 0);
    WC_ASSERT(rs_wg_sealed_kind("$rswg2", name, sizeof name) == RS_WG_SEALED_NEWER && strcmp(name, "rswg2") == 0);
    return 0;
}

/* Passwords, the KDF seam, and the largest settings still fit a profile. */
/* Change password: the new value opens with the new password only; a wrong old one changes nothing. */
static int test_seal_reseal(void) {
    const seal_kat_t *k = &k_seal_kat[1];   /* 8 MiB: a cheap source; the result has the default cost */
    proven_allocator_t a = proven_heap_allocator();
    const proven_mem_view_t oldp = { .ptr = (const proven_byte_t *)k->pw, .size = strlen(k->pw) };
    const proven_mem_view_t newp = { .ptr = (const proven_byte_t *)"a new pass", .size = 10 };
    char out[RS_PROFILE_WG_CAP];
    WC_ASSERT(rs_wg_reseal_pw(a, k->sealed, oldp, newp, out, sizeof out) == PROVEN_OK);
    WC_ASSERT(rs_wg_sealed_kind(out, nullptr, 0) == RS_WG_SEALED_PASSWORD && strcmp(out, k->sealed) != 0);
    rs_wg_seal_params_t got, def = rs_wg_seal_default();
    uint8_t salt[RS_WG_SALT_LEN];
    WC_ASSERT(rs_wg_sealed_params(out, &got, salt, nullptr, 0) == PROVEN_OK && memcmp(&got, &def, sizeof got) == 0 &&
              memcmp(salt, k->salt, sizeof salt) != 0);
    uint8_t back[RS_WG_PLAIN_CAP];
    size_t bl = 0;
    WC_ASSERT(rs_wg_open_pw(a, out, newp, back, sizeof back, &bl) == PROVEN_OK &&
              bl == strlen(k_seal_plain) && memcmp(back, k_seal_plain, bl) == 0);
    WC_ASSERT(rs_wg_open_pw(a, out, oldp, back, sizeof back, &bl) == PROVEN_ERR_UNTRUSTED && all_zero(back, sizeof back));
    /* a wrong old password, an empty or too long new one, a value of the test build: nothing */
    char none[RS_PROFILE_WG_CAP];
    memset(none, 'x', sizeof none);
    WC_ASSERT(rs_wg_reseal_pw(a, k->sealed, newp, newp, none, sizeof none) == PROVEN_ERR_UNTRUSTED && all_zero((const uint8_t *)none, sizeof none));
    WC_ASSERT(rs_wg_reseal_pw(a, k->sealed, oldp, (proven_mem_view_t){ .ptr = (const proven_byte_t *)"", .size = 0 },
                              none, sizeof none) == PROVEN_ERR_INVALID_ARG && none[0] == 0);
    static char big[RS_WG_PW_MAX + 1];
    memset(big, 'p', sizeof big);
    WC_ASSERT(rs_wg_reseal_pw(a, k->sealed, oldp, (proven_mem_view_t){ .ptr = (const proven_byte_t *)big, .size = sizeof big },
                              none, sizeof none) == PROVEN_ERR_LIMIT && none[0] == 0);
    WC_ASSERT(rs_wg_reseal_pw(a, "AAAABBBBCCCC", oldp, newp, none, sizeof none) != PROVEN_OK && none[0] == 0);
    return 0;
}

static int test_seal_limits(void) {
    proven_allocator_t a = proven_heap_allocator();
    rs_wg_seal_params_t def = rs_wg_seal_default();
    WC_ASSERT(def.kdf == RS_WG_KDF_ARGON2ID && def.m_kib == 65536u && def.t == 10u && def.p == 1u &&
              def.cipher == RS_WG_CIPHER_XCHACHA20_POLY1305);
    uint8_t salt[RS_WG_SALT_LEN] = { 1 }, key[RS_WG_SEAL_KEY_LEN];
    char pw[RS_WG_PW_MAX + 1];
    memset(pw, 'p', sizeof pw);
    memset(key, 0x55, sizeof key);
    WC_ASSERT(rs_wg_kdf(a, &def, (proven_mem_view_t){ .ptr = (const proven_byte_t *)pw, .size = 0 }, salt, key) == PROVEN_ERR_INVALID_ARG &&
              all_zero(key, sizeof key));
    WC_ASSERT(rs_wg_kdf(a, &def, (proven_mem_view_t){ .ptr = (const proven_byte_t *)pw, .size = RS_WG_PW_MAX + 1 }, salt, key) == PROVEN_ERR_LIMIT);
    rs_wg_seal_params_t big = def;
    big.m_kib = 2u * 1024u * 1024u;
    WC_ASSERT(rs_wg_kdf(a, &big, (proven_mem_view_t){ .ptr = (const proven_byte_t *)pw, .size = 8 }, salt, key) == PROVEN_ERR_LIMIT);
    char out[RS_PROFILE_WG_CAP];
    out[0] = 'x';
    proven_err_t e = rs_wg_seal_pw(a, (proven_mem_view_t){ .ptr = (const proven_byte_t *)pw, .size = RS_WG_PW_MAX },
                                   (proven_mem_view_t){ .ptr = (const proven_byte_t *)"x", .size = 1 },
                                   out, sizeof out);
#if RS_WG_ARGON2ID_AVAILABLE
    WC_ASSERT(e == PROVEN_OK && rs_wg_sealed_kind(out, nullptr, 0) == RS_WG_SEALED_PASSWORD);
    char again[RS_PROFILE_WG_CAP];
    WC_ASSERT(rs_wg_seal_pw(a, (proven_mem_view_t){ .ptr = (const proven_byte_t *)pw, .size = 8 },
                            (proven_mem_view_t){ .ptr = (const proven_byte_t *)"x", .size = 1 }, again, sizeof again) == PROVEN_OK);
    WC_ASSERT(strcmp(out, again) != 0);                                 /* a fresh salt and nonce each time */
#else
    WC_ASSERT(e == PROVEN_ERR_UNSUPPORTED && out[0] == 0);
#endif

    /* the largest .conf the reader takes, sealed with the largest header, fits RS_PROFILE_WG_CAP */
    char conf[4096];
    int n = snprintf(conf, sizeof conf, "[Interface]\nPrivateKey=" K_SEQ "\nAddress=255.255.255.254/32\nMTU=1500\n"
                     "DNS=255.255.255.251, 255.255.255.252, 255.255.255.253, 255.255.255.254\n[Peer]\nPublicKey=" K_A5
                     "\nPresharedKey=" K_3C "\nPersistentKeepalive=65535\nEndpoint=");
    for (int i = 0; i < RS_WG_HOST_CAP - 1; ++i) conf[n++] = (char)('a' + i % 26);
    n += snprintf(conf + n, sizeof conf - (size_t)n, ":65535\nAllowedIPs=");
    for (int i = 0; i < RS_WG_MAX_ALLOWED; ++i) n += snprintf(conf + n, sizeof conf - (size_t)n, "%s255.255.%d.%d/32", i ? ", " : "", 200 + i, 250 + i % 5);
    n += snprintf(conf + n, sizeof conf - (size_t)n, "\n");
    rs_wg_conf_t c;
    rs_wg_conf_diag_t d;
    WC_ASSERT(parse(conf, &c, &d) == PROVEN_OK && c.allowed_count == RS_WG_MAX_ALLOWED && c.dns_count == RS_WG_MAX_DNS);
    char canon[RS_WG_PLAIN_CAP];
    size_t cn = 0;
    WC_ASSERT(rs_wg_conf_format(&c, canon, sizeof canon, &cn) == PROVEN_OK);
    rs_wg_conf_wipe(&c);
    rs_wg_seal_params_t max = { .kdf = RS_WG_KDF_ARGON2ID, .m_kib = 1024u * 1024u, .t = 10u, .p = 4u,
                                .cipher = RS_WG_CIPHER_XCHACHA20_POLY1305 };
    uint8_t nonce[RS_WG_NONCE_LEN] = { 0 };
    WC_ASSERT(rs_wg_seal_with_key(&max, salt, nonce, key, (proven_mem_view_t){ .ptr = (const proven_byte_t *)canon, .size = cn },
                                  out, sizeof out) == PROVEN_OK);
    rs_profile_t p = { .name = "max", .host = "10.0.0.1", .port = 5900 };
    WC_ASSERT(strlen(out) < sizeof p.wg_conf_sealed);
    memcpy(p.wg_conf_sealed, out, strlen(out) + 1);
    WC_ASSERT(rs_profile_validate(&p) == PROVEN_OK);
    /* and so does any text up to RS_WG_PLAIN_CAP; past it is refused */
    static char fill[RS_WG_PLAIN_CAP + 1];
    memset(fill, 'x', sizeof fill);
    WC_ASSERT(rs_wg_seal_with_key(&max, salt, nonce, key, (proven_mem_view_t){ .ptr = (const proven_byte_t *)fill, .size = RS_WG_PLAIN_CAP },
                                  out, sizeof out) == PROVEN_OK);
    WC_ASSERT(rs_wg_seal_with_key(&max, salt, nonce, key, (proven_mem_view_t){ .ptr = (const proven_byte_t *)fill, .size = RS_WG_PLAIN_CAP + 1 },
                                  out, sizeof out) == PROVEN_ERR_LIMIT);
    WC_ASSERT(rs_wg_seal_with_key(&max, salt, nonce, key, (proven_mem_view_t){ .ptr = (const proven_byte_t *)fill, .size = 100 },
                                  out, 120) == PROVEN_ERR_OUT_OF_BOUNDS && all_zero(out, 120));
    return 0;
}

int test_wg_conf_run_all(void) {
    if (test_full()) return 1;
    if (test_rejects()) return 1;
    if (test_format_roundtrip()) return 1;
    if (test_profile_and_seal()) return 1;
    if (test_seal_kat()) return 1;
    if (test_seal_rejects()) return 1;
    if (test_seal_limits()) return 1;
    if (test_seal_reseal()) return 1;
    printf("rubraspice test_wg_conf: .conf reading, rejects, wiping, canonical form, profile field, password sealing and change (%s; "
           "64 MiB/10/1 derive %ld ms) passed\n",
           RS_WG_ARGON2ID_AVAILABLE ? "Argon2id vectors" : "Argon2id NOT RUN: not in proven yet", g_default_kdf_ms);
    return 0;
}
