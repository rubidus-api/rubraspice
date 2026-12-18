# SPDX-License-Identifier: MIT
"""Test-only WireGuard initiator (plan wg-tunnel). Written from the WireGuard paper and
wireguard.com/protocol, independent of the C code under src/. Not shipped; never used by the
client. Crypto: hashlib.blake2s and the `cryptography` package.

Secrets passed in are never printed; nothing here logs keys or decrypted payloads."""

import base64
import hashlib
import hmac
import os
import socket
import struct
import time

from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives import serialization

CONSTRUCTION = b"Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s"
IDENTIFIER = b"WireGuard v1 zx2c4 Jason@zx2c4.com"
LABEL_MAC1 = b"mac1----"


def HASH(b):
    return hashlib.blake2s(b).digest()


def MAC(key, b):
    return hashlib.blake2s(b, digest_size=16, key=key).digest()


def HMAC(key, b):
    return hmac.new(key, b, hashlib.blake2s).digest()


def KDF(n, key, inp):
    t0 = HMAC(key, inp)
    out, prev = [], b""
    for i in range(1, n + 1):
        prev = HMAC(t0, prev + bytes([i]))
        out.append(prev)
    return out


def AEAD(key, counter, plain, ad):
    return ChaCha20Poly1305(key).encrypt(b"\0" * 4 + struct.pack("<Q", counter), plain, ad)


def AEAD_OPEN(key, counter, ct, ad):
    return ChaCha20Poly1305(key).decrypt(b"\0" * 4 + struct.pack("<Q", counter), ct, ad)


def pub_bytes(priv):
    return priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def DH(priv, pub):
    return priv.exchange(X25519PublicKey.from_public_bytes(pub))


def tai64n(now=None):
    now = time.time() if now is None else now
    sec = int(now)
    return struct.pack(">QI", 0x400000000000000A + sec, int((now - sec) * 1e9))


def parse_conf(path):
    conf, sec = {}, None
    for line in open(path, encoding="utf-8"):
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        if s.startswith("[") and s.endswith("]"):
            sec = s[1:-1].lower()
            continue
        k, _, v = s.partition("=")
        conf[(sec, k.strip().lower())] = v.strip()
    return conf


class Initiator:
    """One WireGuard session as initiator."""

    def __init__(self, priv_b64, peer_pub_b64, psk_b64=None):
        self.s_priv = X25519PrivateKey.from_private_bytes(base64.b64decode(priv_b64))
        self.s_pub = pub_bytes(self.s_priv)
        self.r_pub = base64.b64decode(peer_pub_b64)
        self.psk = base64.b64decode(psk_b64) if psk_b64 else b"\0" * 32
        self.send_ctr = 0

    def initiation(self):
        self.idx = struct.unpack("<I", os.urandom(4))[0]
        C = HASH(CONSTRUCTION)
        H = HASH(C + IDENTIFIER)
        H = HASH(H + self.r_pub)
        self.e_priv = X25519PrivateKey.generate()
        e_pub = pub_bytes(self.e_priv)
        (C,) = KDF(1, C, e_pub)
        H = HASH(H + e_pub)
        C, k = KDF(2, C, DH(self.e_priv, self.r_pub))
        enc_static = AEAD(k, 0, self.s_pub, H)
        H = HASH(H + enc_static)
        C, k = KDF(2, C, DH(self.s_priv, self.r_pub))
        enc_ts = AEAD(k, 0, tai64n(), H)
        H = HASH(H + enc_ts)
        self.C, self.H = C, H
        msg = struct.pack("<BxxxI", 1, self.idx) + e_pub + enc_static + enc_ts
        msg += MAC(HASH(LABEL_MAC1 + self.r_pub), msg)
        return msg + b"\0" * 16

    def response(self, msg):
        """Consumes a handshake response; raises on anything wrong."""
        if len(msg) != 92 or msg[0] != 2:
            raise ValueError("not a handshake response")
        r_idx, i_idx = struct.unpack("<II", msg[4:12])
        if i_idx != self.idx:
            raise ValueError("response for another handshake")
        if not hmac.compare_digest(MAC(HASH(LABEL_MAC1 + self.s_pub), msg[:60]), msg[60:76]):
            raise ValueError("bad mac1")
        e_r = msg[12:44]
        C, H = self.C, self.H
        (C,) = KDF(1, C, e_r)
        H = HASH(H + e_r)
        (C,) = KDF(1, C, DH(self.e_priv, e_r))
        (C,) = KDF(1, C, DH(self.s_priv, e_r))
        C, T, k = KDF(3, C, self.psk)
        H = HASH(H + T)
        AEAD_OPEN(k, 0, msg[44:60], H)   # empty payload; raises InvalidTag on a wrong peer
        self.t_send, self.t_recv = KDF(2, C, b"")
        self.r_idx = r_idx
        self.send_ctr = 0
        self.e_priv = None

    def seal(self, ip_packet):
        pad = (-len(ip_packet)) % 16
        ct = AEAD(self.t_send, self.send_ctr, ip_packet + b"\0" * pad, b"")
        msg = struct.pack("<BxxxIQ", 4, self.r_idx, self.send_ctr) + ct
        self.send_ctr += 1
        return msg

    def open(self, msg):
        """Returns the inner IP packet (padding removed by its IPv4 length), b"" for a keepalive."""
        if len(msg) < 32 or msg[0] != 4:
            raise ValueError("not transport data")
        idx, ctr = struct.unpack("<IQ", msg[4:16])
        if idx != self.idx:
            raise ValueError("other receiver index")
        plain = AEAD_OPEN(self.t_recv, ctr, msg[16:], b"")
        if not plain:
            return b""
        if plain[0] >> 4 == 4:
            return plain[: struct.unpack(">H", plain[2:4])[0]]
        return plain


def connect(conf_path, timeout=5.0):
    """Handshake with the peer in a wg-quick style .conf. Returns (initiator, socket, endpoint,
    local IPv4 as int, prefix length, the conf dict)."""
    conf = parse_conf(conf_path)
    ini = Initiator(conf[("interface", "privatekey")], conf[("peer", "publickey")],
                    conf.get(("peer", "presharedkey")))
    host, _, port = conf[("peer", "endpoint")].rpartition(":")
    ep = (socket.gethostbyname(host.strip("[]")), int(port))
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(timeout)
    sock.sendto(ini.initiation(), ep)
    while True:
        data, frm = sock.recvfrom(2048)
        if frm == ep and data and data[0] == 2:
            ini.response(data)
            break
    addr = conf[("interface", "address")].split(",")[0].strip()
    ip, _, plen = addr.partition("/")
    return ini, sock, ep, struct.unpack(">I", socket.inet_aton(ip))[0], int(plen or 32), conf
