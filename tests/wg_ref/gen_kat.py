# SPDX-License-Identifier: MIT
"""Writes tests/test_wg_kat.h: WireGuard messages computed by this independent Python code
(hashlib.blake2s, `cryptography`, HChaCha20 below) for fixed, made-up keys, so the C initiator
(src/core/rs_wg.c) can be checked byte for byte (plan wg-tunnel P1, T026).

Run from the project root: python3 -I tests/wg_ref/gen_kat.py > tests/test_wg_kat.h
Every key here is a fixed pattern used only by the tests; none is a real key."""

import struct
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from wg_ref import (CONSTRUCTION, IDENTIFIER, LABEL_MAC1, HASH, MAC, KDF, AEAD, AEAD_OPEN,  # noqa: E402
                    pub_bytes, DH)
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey  # noqa: E402
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305  # noqa: E402

LABEL_COOKIE = b"cookie--"


def pattern(seed):
    return bytes((seed + 7 * i) & 255 for i in range(32))


def priv(b):
    return X25519PrivateKey.from_private_bytes(b)


def rotl(v, n):
    return ((v << n) & 0xFFFFFFFF) | (v >> (32 - n))


def hchacha20(key, inp):
    """draft-irtf-cfrg-xchacha-03 section 2.2, checked against its 2.2.1 vector below."""
    s = [0x61707865, 0x3320646E, 0x79622D32, 0x6B206574]
    s += list(struct.unpack("<8I", key)) + list(struct.unpack("<4I", inp))

    def qr(a, b, c, d):
        s[a] = (s[a] + s[b]) & 0xFFFFFFFF; s[d] = rotl(s[d] ^ s[a], 16)
        s[c] = (s[c] + s[d]) & 0xFFFFFFFF; s[b] = rotl(s[b] ^ s[c], 12)
        s[a] = (s[a] + s[b]) & 0xFFFFFFFF; s[d] = rotl(s[d] ^ s[a], 8)
        s[c] = (s[c] + s[d]) & 0xFFFFFFFF; s[b] = rotl(s[b] ^ s[c], 7)
    for _ in range(10):
        qr(0, 4, 8, 12); qr(1, 5, 9, 13); qr(2, 6, 10, 14); qr(3, 7, 11, 15)
        qr(0, 5, 10, 15); qr(1, 6, 11, 12); qr(2, 7, 8, 13); qr(3, 4, 9, 14)
    return struct.pack("<8I", *(s[0:4] + s[12:16]))


_hk = bytes(range(32))
_hi = bytes.fromhex("000000090000004a0000000031415927")
assert hchacha20(_hk, _hi).hex() == "82413b4227b27bfed30e42508a877d73a0f9e4d58a74a853c12ec41326d3ecdc"


def xseal(key, nonce24, plain, ad):
    sub = hchacha20(key, nonce24[:16])
    return ChaCha20Poly1305(sub).encrypt(b"\0" * 4 + nonce24[16:], plain, ad)


def tai64n(wall_ns):
    return struct.pack(">QI", 0x400000000000000A + wall_ns // 10**9, wall_ns % 10**9)


def initiation(s_i, r_pub, e_priv_b, idx, wall_ns, cookie=None):
    C = HASH(CONSTRUCTION)
    H = HASH(C + IDENTIFIER)
    H = HASH(H + r_pub)
    e = priv(e_priv_b)
    e_pub = pub_bytes(e)
    (C,) = KDF(1, C, e_pub)
    H = HASH(H + e_pub)
    C, k = KDF(2, C, DH(e, r_pub))
    enc_static = AEAD(k, 0, pub_bytes(s_i), H)
    H = HASH(H + enc_static)
    C, k = KDF(2, C, DH(s_i, r_pub))
    enc_ts = AEAD(k, 0, tai64n(wall_ns), H)
    H = HASH(H + enc_ts)
    msg = struct.pack("<BxxxI", 1, idx) + e_pub + enc_static + enc_ts
    msg += MAC(HASH(LABEL_MAC1 + r_pub), msg)
    msg += MAC(cookie, msg) if cookie else b"\0" * 16
    return msg


def respond(s_r, psk, init, e_r_b, r_idx):
    """The responder's side, also checking the initiation the C code will be compared to."""
    r_pub = pub_bytes(s_r)
    assert MAC(HASH(LABEL_MAC1 + r_pub), init[:116]) == init[116:132]
    C = HASH(CONSTRUCTION)
    H = HASH(C + IDENTIFIER)
    H = HASH(H + r_pub)
    e_i = init[8:40]
    (C,) = KDF(1, C, e_i)
    H = HASH(H + e_i)
    C, k = KDF(2, C, DH(s_r, e_i))
    s_i_pub = AEAD_OPEN(k, 0, init[40:88], H)
    H = HASH(H + init[40:88])
    C, k = KDF(2, C, DH(s_r, s_i_pub))
    AEAD_OPEN(k, 0, init[88:116], H)
    H = HASH(H + init[88:116])
    e = priv(e_r_b)
    e_pub = pub_bytes(e)
    (C,) = KDF(1, C, e_pub)
    H = HASH(H + e_pub)
    (C,) = KDF(1, C, DH(e, e_i))
    (C,) = KDF(1, C, DH(e, s_i_pub))
    C, T, k = KDF(3, C, psk)
    H = HASH(H + T)
    enc_empty = AEAD(k, 0, b"", H)
    i_idx = struct.unpack("<I", init[4:8])[0]
    msg = struct.pack("<BxxxII", 2, r_idx, i_idx) + e_pub + enc_empty
    msg += MAC(HASH(LABEL_MAC1 + s_i_pub), msg) + b"\0" * 16
    i_send, i_recv = KDF(2, C, b"")
    return msg, i_send, i_recv


def data(key, recv_idx, ctr, plain, mtu=1420):
    padded = min((len(plain) + 15) & ~15, max(mtu, len(plain)))
    return struct.pack("<BxxxIQ", 4, recv_idx, ctr) + AEAD(key, ctr, plain + b"\0" * (padded - len(plain)), b"")


def ipv4(src, dst, payload):
    hdr = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(payload), 0x1234, 0x4000, 64, 6, 0,
                      bytes(src), bytes(dst))
    s = sum(struct.unpack(">10H", hdr))
    s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    return hdr[:10] + struct.pack(">H", ~s & 0xFFFF) + hdr[12:] + payload


def c_bytes(name, b):
    lines = [f"static const uint8_t {name}[{len(b)}] = {{"]
    for i in range(0, len(b), 16):
        lines.append("    " + ", ".join(f"0x{x:02x}" for x in b[i:i + 16]) + ",")
    lines.append("};")
    return "\n".join(lines)


def main():
    S_I, S_R, PSK = pattern(0x11), pattern(0x52), pattern(0xA3)
    E_I1, E_I2, E_R = pattern(0x24), pattern(0x35), pattern(0x66)
    IDX1, IDX2, R_IDX = 0x11223344, 0x55667788, 0x0A0B0C0D
    WALL1, WALL2 = 1765000000123456789, 1765000005987654321
    s_i, s_r = priv(S_I), priv(S_R)
    r_pub = pub_bytes(s_r)

    init1 = initiation(s_i, r_pub, E_I1, IDX1, WALL1)
    # The responder is under load: a cookie reply to init1, then init2 carries mac2.
    cookie = bytes((0xC0 + i) & 255 for i in range(16))
    nonce = bytes((0x90 + 3 * i) & 255 for i in range(24))
    cookie_reply = struct.pack("<BxxxI", 3, IDX1) + nonce + xseal(HASH(LABEL_COOKIE + r_pub), nonce, cookie,
                                                                 init1[116:132])
    init2 = initiation(s_i, r_pub, E_I2, IDX2, WALL2, cookie)
    resp, i_send, i_recv = respond(s_r, PSK, init2, E_R, R_IDX)

    keepalive = data(i_send, R_IDX, 0, b"")
    pkt_out = ipv4([10, 9, 0, 2], [10, 9, 0, 1], bytes(range(40)))
    data_out = data(i_send, R_IDX, 1, pkt_out)
    pkt_in = ipv4([10, 9, 0, 1], [10, 9, 0, 2], bytes((200 - i) & 255 for i in range(23)))
    data_in = data(i_recv, IDX2, 0, pkt_in)
    full = ipv4([10, 9, 0, 1], [10, 9, 0, 2], bytes(i & 255 for i in range(1420 - 20)))
    data_full = data(i_recv, IDX2, 1, full)                  # 1420: not padded past the MTU

    # rs_wg_link over loopback: a response straight to init1, then data from inside and outside
    # AllowedIPs (10.9.0.0/24).
    resp_i1, _, i_recv1 = respond(s_r, PSK, init1, E_R, R_IDX)
    pkt_allowed = ipv4([10, 9, 0, 1], [10, 9, 0, 2], b"inside")
    pkt_outside = ipv4([10, 77, 0, 1], [10, 9, 0, 2], b"outside")
    data_allowed = data(i_recv1, IDX1, 1, pkt_allowed)
    data_outside = data(i_recv1, IDX1, 0, pkt_outside)

    # Rekey: a second session. The wall clock went back, so the timestamp must be the last one
    # plus one (TAI64N strictly increasing); the cookie is too old by then (no mac2).
    E_I3, E_R2, IDX3, R_IDX2 = pattern(0x47), pattern(0x78), 0x99AABBCC, 0x01020304
    init3 = initiation(s_i, r_pub, E_I3, IDX3, WALL2 + 1)
    resp2, i_send2, i_recv2 = respond(s_r, PSK, init3, E_R2, R_IDX2)
    keepalive2 = data(i_send2, R_IDX2, 0, b"")
    data_old = data(i_recv, IDX2, 2, pkt_in)                 # late packet of session 1: accepted
    data_old2 = data(i_recv, IDX2, 3, pkt_in)                # after REJECT_AFTER_TIME: refused
    data_new = data(i_recv2, IDX3, 0, pkt_in)
    # Replay window (2048): counters in order of arrival, and whether each must be taken.
    seen, top, window = set(), 0, []
    for ctr in [1, 1, 2100, 52, 51, 2099, 2100, 4000, 1953, 1952, 7000, 3]:
        ok = ctr not in seen and (ctr >= top or top - 1 - ctr < 2048)
        if ok:
            seen.add(ctr)
            top = max(top, ctr + 1)
        window.append((ctr, ok, data(i_recv2, IDX3, ctr, pkt_in)))

    out = ["/* SPDX-License-Identifier: MIT */",
           "/* Generated by tests/wg_ref/gen_kat.py (independent Python WireGuard code). Do not edit.",
           " * Every key is a fixed made-up pattern used only by tests. */",
           "#ifndef TEST_WG_KAT_H", "#define TEST_WG_KAT_H", "", "#include <stdbool.h>", "#include <stdint.h>", ""]
    for name, b in [("KAT_S_I", S_I), ("KAT_R_PUB", r_pub), ("KAT_PSK", PSK), ("KAT_E_I1", E_I1),
                    ("KAT_E_I2", E_I2), ("KAT_INIT1", init1), ("KAT_COOKIE_REPLY", cookie_reply),
                    ("KAT_INIT2", init2), ("KAT_RESP", resp), ("KAT_KEEPALIVE", keepalive),
                    ("KAT_PKT_OUT", pkt_out), ("KAT_DATA_OUT", data_out), ("KAT_PKT_IN", pkt_in),
                    ("KAT_DATA_IN", data_in), ("KAT_PKT_FULL", full), ("KAT_DATA_FULL", data_full),
                    ("KAT_E_I3", E_I3), ("KAT_INIT3", init3), ("KAT_RESP2", resp2),
                    ("KAT_KEEPALIVE2", keepalive2), ("KAT_DATA_OLD", data_old), ("KAT_DATA_OLD2", data_old2),
                    ("KAT_DATA_NEW", data_new), ("KAT_RESP_I1", resp_i1), ("KAT_PKT_ALLOWED", pkt_allowed),
                    ("KAT_DATA_ALLOWED", data_allowed), ("KAT_DATA_OUTSIDE", data_outside)]:
        out.append(c_bytes(name, b))
    out.append(f"static const uint8_t KAT_WIN_MSG[{len(window)}][{len(window[0][2])}] = {{")
    for _, _, m in window:
        out.append("    { " + ", ".join(f"0x{x:02x}" for x in m) + " },")
    out.append("};")
    out.append(f"static const bool KAT_WIN_OK[{len(window)}] = {{ "
               + ", ".join("true" if ok else "false" for _, ok, _ in window) + " };")
    out += [f"#define KAT_IDX1 0x{IDX1:08x}u", f"#define KAT_IDX2 0x{IDX2:08x}u",
            f"#define KAT_R_IDX 0x{R_IDX:08x}u", f"#define KAT_IDX3 0x{IDX3:08x}u", f"#define KAT_WALL1 {WALL1}ll",
            f"#define KAT_WALL2 {WALL2}ll", "", "#endif /* TEST_WG_KAT_H */", ""]
    sys.stdout.write("\n".join(out))


if __name__ == "__main__":
    main()
