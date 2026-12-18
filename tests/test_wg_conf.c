/* SPDX-License-Identifier: MIT */
/* rs_wg_conf: the WireGuard .conf reader (plan wg-tunnel P4). Keys here are test patterns. */
#include "test_wg_conf.h"

#include "rs_profiles.h"
#include "rs_secret.h"
#include "rs_settings.h"
#include "rs_wg_conf.h"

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
    /* the sealed text is stored and read back as is; anything but Base64 is refused */
    rs_profile_list_t list;
    rs_profile_list_init(&list);
    rs_profile_t p = { .name = "lab", .host = "10.8.0.20", .port = 5900, .use_tls = true };
    snprintf(p.wg_conf_sealed, sizeof p.wg_conf_sealed, "AQID+/AAAA==");
    WC_ASSERT(rs_profile_list_add_or_update(&list, &p) == PROVEN_OK);
    rs_profile_t q = { .name = "plain", .host = "vm.example", .port = 5901 };
    WC_ASSERT(rs_profile_list_add_or_update(&list, &q) == PROVEN_OK);
    proven_allocator_t a = proven_heap_allocator();
    proven_u8str_t text = { 0 };
    WC_ASSERT(rs_profiles_format(&list, a, &text) == PROVEN_OK);
    proven_u8str_view_t tv = proven_u8str_as_view(&text);
    WC_ASSERT(proven_u8str_view_find(tv, 0u, PROVEN_LIT("wg_conf_sealed=AQID+/AAAA==\n")) != PROVEN_INDEX_NOT_FOUND);
    rs_profile_list_t back;
    WC_ASSERT(rs_profiles_parse(&back, tv) == PROVEN_OK && back.count == 2);
    WC_ASSERT(strcmp(back.items[0].wg_conf_sealed, "AQID+/AAAA==") == 0 && back.items[1].wg_conf_sealed[0] == 0);
    proven_u8str_destroy(a, &text);
    snprintf(p.wg_conf_sealed, sizeof p.wg_conf_sealed, "[Interface]");
    WC_ASSERT(rs_profile_validate(&p) == PROVEN_ERR_INVALID_ARG);

    const char *conf =
        "[Interface]\nPrivateKey=" K_SEQ "\nAddress=10.8.0.2/24\n[Peer]\nPublicKey=" K_A5
        "\nEndpoint=192.0.2.1:51820\nAllowedIPs=10.8.0.0/24\n";
    char sealed[RS_PROFILE_WG_CAP];
    rs_wg_conf_diag_t d;
    proven_err_t e = rs_wg_conf_seal((proven_u8str_view_t){ .ptr = (const proven_u8 *)conf, .size = strlen(conf) },
                                     sealed, sizeof sealed, &d);
#ifdef _WIN32
    WC_ASSERT(e == PROVEN_OK && strlen(sealed) > 100 && strstr(sealed, "AAECAwQF") == nullptr);
    rs_wg_conf_t c;
    WC_ASSERT(rs_wg_conf_unseal(sealed, &c, &d) == PROVEN_OK);
    WC_ASSERT(c.private_key[31] == 31 && c.peer_public_key[0] == 0xA5 && c.address.ip == 0x0A080002u);
    rs_wg_conf_wipe(&c);
    sealed[60] = sealed[60] == 'A' ? 'B' : 'A';            /* a damaged blob */
    WC_ASSERT(rs_wg_conf_unseal(sealed, &c, &d) == PROVEN_ERR_PERMISSION && all_zero(&c, sizeof c));
    WC_ASSERT(rs_wg_conf_unseal("not base64!", &c, &d) == PROVEN_ERR_INVALID_ENCODING);
    /* a bad .conf is refused before anything is sealed */
    WC_ASSERT(rs_wg_conf_seal(PROVEN_LIT("[Interface]\nPrivateKey=x\n"), sealed, sizeof sealed, &d) ==
                  PROVEN_ERR_INVALID_FORMAT && sealed[0] == 0);
#else
    WC_ASSERT(e == PROVEN_ERR_UNSUPPORTED && sealed[0] == 0);
    rs_wg_conf_t c;
    WC_ASSERT(rs_wg_conf_unseal("AQID", &c, &d) == PROVEN_ERR_UNSUPPORTED);
#endif
    return 0;
}

int test_wg_conf_run_all(void) {
    if (test_full()) return 1;
    if (test_rejects()) return 1;
    if (test_format_roundtrip()) return 1;
    if (test_profile_and_seal()) return 1;
    printf("rubraspice test_wg_conf: .conf reading, rejects, wiping, canonical form, profile field, sealing passed\n");
    return 0;
}
