# SPDX-License-Identifier: MIT
"""Live interop: rs_utcp (C, through ctypes) talking TCP to a real TCP stack inside a real
WireGuard tunnel, the tunnel run by the test-only Python initiator (wg_ref.py).

usage: python3 -I tests/wg_ref/live_utcp.py <wg-quick .conf> [dns|http] [loss-percent]
The target is the conf's DNS server: "dns" sends RS_LIVE_DNS_QUERIES (default 40) pipelined DNS-over-TCP queries to port 53,
"http" fetches / from port 80 there and counts the bytes. loss-percent drops that share of tunnel
packets in both directions, to drive retransmission. Prints results only:
no keys, no addresses, no names."""

import ctypes
import os
import random
import select
import socket
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import wg_ref  # noqa: E402


def build_lib():
    out = os.path.join(ROOT, "build", "wg_ref")
    os.makedirs(out, exist_ok=True)
    lib = os.path.join(out, "librs_utcp.so")
    subprocess.check_call(["cc", "-std=c23", "-O1", "-g", "-shared", "-fPIC", "-Wall", "-Wextra", "-Werror",
                           "-I" + os.path.join(ROOT, "src", "core"),
                           os.path.join(ROOT, "src", "core", "rs_utcp.c"), os.path.join(HERE, "utcp_shim.c"),
                           "-o", lib])
    L = ctypes.CDLL(lib)
    L.rs_utcp_shim_sizeof.restype = ctypes.c_size_t
    L.rs_utcp_init.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint16, ctypes.c_uint64]
    L.rs_utcp_connect.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint16, ctypes.c_uint64]
    L.rs_utcp_input.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint64]
    L.rs_utcp_output.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t]
    L.rs_utcp_output.restype = ctypes.c_size_t
    L.rs_utcp_next_timer.argtypes = [ctypes.c_void_p]
    L.rs_utcp_next_timer.restype = ctypes.c_uint64
    L.rs_utcp_write.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_size_t]
    L.rs_utcp_write.restype = ctypes.c_size_t
    L.rs_utcp_read.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint64]
    L.rs_utcp_read.restype = ctypes.c_size_t
    L.rs_utcp_close.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_uint64]
    return L


class Status(ctypes.Structure):
    _fields_ = [("phase", ctypes.c_int), ("err", ctypes.c_int), ("eof", ctypes.c_bool),
                ("readable", ctypes.c_size_t), ("writable", ctypes.c_size_t)]


def now_ms(t0):
    return int((time.monotonic() - t0) * 1000) + 1


def main():
    conf_path = sys.argv[1]
    mode = sys.argv[2] if len(sys.argv) > 2 else "dns"
    loss = float(sys.argv[3]) / 100.0 if len(sys.argv) > 3 else 0.0
    port = 80 if mode == "http" else 53
    if mode == "bulk":
        return bulk(conf_path, loss)
    rnd = random.Random(7)
    dropped = [0, 0]
    L = build_lib()
    L.rs_utcp_status.argtypes = [ctypes.c_void_p, ctypes.c_int]
    L.rs_utcp_status.restype = Status

    t_hs = time.monotonic()
    ini, sock, ep, local_ip, plen, conf = wg_ref.connect(conf_path)
    print(f"handshake: ok in {int((time.monotonic() - t_hs) * 1000)} ms (PSK {'yes' if conf.get(('peer', 'presharedkey')) else 'no'})")
    dns = conf[("interface", "dns")].split(",")[0].strip()
    target = struct.unpack(">I", socket.inet_aton(dns))[0]
    mtu = int(conf.get(("interface", "mtu"), "1420"))

    st = ctypes.create_string_buffer(L.rs_utcp_shim_sizeof())
    L.rs_utcp_init(st, local_ip, mtu, random.SystemRandom().getrandbits(64))
    t0 = time.monotonic()
    cid = L.rs_utcp_connect(st, target, port, now_ms(t0))
    assert cid >= 0
    out = ctypes.create_string_buffer(2048)

    # DNS over TCP: two-byte length + query for "example.com" A, sent 40 times (pipelined)
    q = struct.pack(">HHHHHH", 0x1234, 0x0100, 1, 0, 0, 0) + b"\x07example\x03com\x00" + struct.pack(">HH", 1, 1)
    want = int(os.environ.get("RS_LIVE_DNS_QUERIES", "40"))
    msg = b"".join(struct.pack(">H", len(q)) + struct.pack(">H", 0x1000 + i) + q[2:] for i in range(want))
    if mode == "http":
        msg = b"GET / HTTP/1.0\r\nHost: router\r\nConnection: close\r\n\r\n"
    total = 0
    sent = 0
    got = bytearray()
    answers = 0
    t_conn = None
    trace = []
    L.rs_utcp_shim_stats.restype = ctypes.POINTER(ctypes.c_uint64 * 12)

    def tr(d, pkt, dropped_now=False):
        ihl = (pkt[0] & 15) * 4
        t = pkt[ihl:]
        seq, ack = struct.unpack(">II", t[4:12])
        doff = (t[12] >> 4) * 4
        ln = struct.unpack(">H", pkt[2:4])[0] - ihl - doff
        ports = struct.unpack(">HH", t[0:4])
        trace.append((d + ("x" if dropped_now else ""), now_ms(t0), seq, ack, t[13], ln, struct.unpack(">H", t[14:16])[0], ports))
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        n = now_ms(t0)
        s = L.rs_utcp_status(st, cid)
        if s.phase == 1 and t_conn is None:
            t_conn = n
            print(f"tcp connect: ok in {n} ms")
        if s.phase == 2:
            print(f"tcp closed: err={s.err}")
            break
        if mode == "http" and s.eof:
            print(f"http: {total} bytes in {n - (t_conn or 0)} ms, eof ok")
            answers = want
            L.rs_utcp_close(st, cid, n)
            break
        if s.phase == 1 and sent < len(msg):
            sent += L.rs_utcp_write(st, cid, msg[sent:], len(msg) - sent)
        if s.readable:
            buf = ctypes.create_string_buffer(s.readable)
            k = L.rs_utcp_read(st, cid, buf, s.readable, n)
            got += buf.raw[:k]
            total += k
            if mode == "http":
                got.clear()
            while len(got) >= 2 and len(got) >= 2 + struct.unpack(">H", got[:2])[0]:
                ln = struct.unpack(">H", got[:2])[0]
                rsp = bytes(got[2:2 + ln])
                del got[:2 + ln]
                if len(rsp) >= 12 and rsp[2] & 0x80:
                    answers += 1
        if answers >= want:
            print(f"dns over tcp: {answers}/{want} answers in {n - (t_conn or 0)} ms")
            L.rs_utcp_close(st, cid, n)
            break
        while True:
            k = L.rs_utcp_output(st, now_ms(t0), out, len(out))
            if not k:
                break
            if loss and rnd.random() < loss:
                dropped[0] += 1
                tr("out", out.raw[:k], True)
                continue
            tr("out", out.raw[:k])
            sock.sendto(ini.seal(out.raw[:k]), ep)
        nt = L.rs_utcp_next_timer(st)
        wait = 0.05 if nt == 0xFFFFFFFFFFFFFFFF else max(0.0, min(0.05, (nt - now_ms(t0)) / 1000))
        r, _, _ = select.select([sock], [], [], wait)
        if r:
            data, frm = sock.recvfrom(4096)
            if frm != ep or not data or data[0] != 4:
                continue
            pkt = ini.open(data)
            if loss and pkt and rnd.random() < loss:
                dropped[1] += 1
                tr("in", pkt, True)
                continue
            if pkt:
                tr("in", pkt)
                L.rs_utcp_input(st, pkt, len(pkt), now_ms(t0))
    else:
        print(f"timeout: answers {answers}/{want}")
        arr = (ctypes.c_uint64 * 26)()
        L.rs_utcp_shim_conn(st, cid, arr)
        names = "st una nxt max base slen swnd cwnd ssth recov dup retries rto rto_at persist_at delack_at rnxt rlen ooo rex pfire acknow recover finq".split()
        print("now", now_ms(t0), " ".join(f"{k}={v}" for k, v in zip(names, arr)))
        irs, iss = arr[24], arr[25]
        dump = os.environ.get("RS_LIVE_TRACE")
        if dump:
            with open(dump, "w") as f:
                for d, tm, seq, ack, fl, ln, win, ports in trace:
                    base_s, base_a = (irs, iss) if d.startswith("in") else (iss, irs)
                    f.write(f"{tm} {d} {ports[0]}>{ports[1]} seq={(seq - base_s) & 0xffffffff} ack={(ack - base_a) & 0xffffffff} fl={fl:02x} len={ln} win={win}\n")
        v = list(L.rs_utcp_shim_stats(st).contents)
        print("stats", v)
        return 1
    # let FIN go out and be acknowledged
    end = time.monotonic() + 3
    while time.monotonic() < end:
        while True:
            k = L.rs_utcp_output(st, now_ms(t0), out, len(out))
            if not k:
                break
            sock.sendto(ini.seal(out.raw[:k]), ep)
        r, _, _ = select.select([sock], [], [], 0.05)
        if r:
            data, frm = sock.recvfrom(4096)
            if frm == ep and data and data[0] == 4:
                pkt = ini.open(data)
                if pkt:
                    L.rs_utcp_input(st, pkt, len(pkt), now_ms(t0))
    L.rs_utcp_shim_stats.restype = ctypes.POINTER(ctypes.c_uint64 * 12)
    v = list(L.rs_utcp_shim_stats(st).contents)
    print(f"dropped by test: out {dropped[0]}, in {dropped[1]}; stack: in {v[0]} out {v[1]} "
          f"retransmits {v[9]} fast {v[11]} timeouts {v[10]} drops(not ours {v[6]}, window {v[8]}, csum {v[5]})")
    return 0 if answers >= want else 1


def bulk(conf_path, loss):
    """Bulk both ways against another TCP stack: RS_LIVE_TARGET=ip:port runs a sink that reads
    8-byte big-endian up and down sizes, the upload, answers its SHA-256, then sends `down`
    bytes. Data is a 64 KiB block repeated (byte i = (i*7+3) & 255)."""
    import hashlib
    rnd = random.Random(11)
    host, tport = os.environ["RS_LIVE_TARGET"].rsplit(":", 1)
    up_n = int(float(os.environ.get("RS_LIVE_BULK_MB", "8")) * 1024 * 1024)
    down_n = int(float(os.environ.get("RS_LIVE_BULK_DOWN_MB", os.environ.get("RS_LIVE_BULK_MB", "8"))) * 1024 * 1024)
    block = bytes((i * 7 + 3) & 255 for i in range(65536))
    L = build_lib()
    L.rs_utcp_status.argtypes = [ctypes.c_void_p, ctypes.c_int]
    L.rs_utcp_status.restype = Status
    L.rs_utcp_shim_stats.restype = ctypes.POINTER(ctypes.c_uint64 * 12)
    t_hs = time.monotonic()
    ini, sock, ep, local_ip, plen, conf = wg_ref.connect(conf_path)
    print(f"handshake: ok in {int((time.monotonic() - t_hs) * 1000)} ms")
    mtu = int(conf.get(("interface", "mtu"), "1420"))
    st = ctypes.create_string_buffer(L.rs_utcp_shim_sizeof())
    L.rs_utcp_init(st, local_ip, mtu, random.SystemRandom().getrandbits(64))
    t0 = time.monotonic()
    cid = L.rs_utcp_connect(st, struct.unpack(">I", socket.inet_aton(host))[0], int(tport), now_ms(t0))
    out = ctypes.create_string_buffer(2048)
    head = struct.pack(">QQ", up_n, down_n)
    sent = 0
    total_up = len(head) + up_n
    rx = bytearray()
    down_got = 0
    down_ok = True
    digest = None
    t_conn = t_up = t_digest = None
    dropped = [0, 0]
    rbuf = ctypes.create_string_buffer(262144)
    deadline = time.monotonic() + 600
    while time.monotonic() < deadline:
        n = now_ms(t0)
        s = L.rs_utcp_status(st, cid)
        if s.phase == 1 and t_conn is None:
            t_conn = n
        if s.phase == 2:
            print(f"tcp closed: err={s.err}")
            return 1
        if s.phase == 1 and sent < total_up and s.writable:
            k = min(s.writable, total_up - sent, 262144)
            if sent < len(head):
                chunk = (head + block)[sent:sent + k]
            else:
                off = sent - len(head)
                chunk = bytearray()
                while len(chunk) < k:
                    b0 = (off + len(chunk)) % 65536
                    chunk += block[b0:b0 + (k - len(chunk))]
            sent += L.rs_utcp_write(st, cid, bytes(chunk), len(chunk))
            if sent == total_up and t_up is None:
                t_up = n
        if s.readable:
            k = L.rs_utcp_read(st, cid, rbuf, min(s.readable, len(rbuf)), n)
            data = rbuf.raw[:k]
            if digest is None:
                rx += data
                if len(rx) >= 32:
                    t_digest = n
                    digest = bytes(rx[:32])
                    data = bytes(rx[32:])
                    rx.clear()
                else:
                    data = b""
            if data:
                pos = 0
                while pos < len(data):
                    b0 = (down_got + pos) % 65536
                    m = min(len(data) - pos, 65536 - b0)
                    if data[pos:pos + m] != block[b0:b0 + m]:
                        down_ok = False
                    pos += m
                down_got += len(data)
        if digest is not None and down_got >= down_n:
            break
        while True:
            k = L.rs_utcp_output(st, now_ms(t0), out, len(out))
            if not k:
                break
            if loss and rnd.random() < loss:
                dropped[0] += 1
                continue
            sock.sendto(ini.seal(out.raw[:k]), ep)
        nt = L.rs_utcp_next_timer(st)
        wait = 0.02 if nt == 0xFFFFFFFFFFFFFFFF else max(0.0, min(0.02, (nt - now_ms(t0)) / 1000))
        r, _, _ = select.select([sock], [], [], wait)
        while r:
            data, frm = sock.recvfrom(4096)
            if frm == ep and data and data[0] == 4:
                pkt = ini.open(data)
                if pkt and loss and rnd.random() < loss:
                    dropped[1] += 1
                elif pkt:
                    L.rs_utcp_input(st, pkt, len(pkt), now_ms(t0))
            r, _, _ = select.select([sock], [], [], 0)
    else:
        print(f"timeout: up sent {sent}/{total_up}, down {down_got}/{down_n}, digest {'yes' if digest else 'no'}")
        return 1
    n = now_ms(t0)
    h = hashlib.sha256()
    for i in range(0, up_n, 65536):
        h.update(block[:min(65536, up_n - i)])
    up_ok = digest == h.digest()
    L.rs_utcp_close(st, cid, n)
    v = list(L.rs_utcp_shim_stats(st).contents)
    mb = up_n / 1048576
    up_ms = (t_digest or n) - (t_conn or 0)
    down_ms = n - (t_digest or n)
    print(f"bulk: up {mb:.0f} MiB sha256 {'ok' if up_ok else 'MISMATCH'} in {up_ms} ms "
          f"(~{mb * 8000 / max(1, up_ms):.0f} Mbit/s), down {down_got / 1048576:.0f} MiB "
          f"{'ok' if down_ok else 'MISMATCH'} in {down_ms} ms (~{down_got / 1048576 * 8000 / max(1, down_ms):.0f} Mbit/s); "
          f"dropped by test out {dropped[0]} in {dropped[1]}; retransmits {v[9]} fast {v[11]} timeouts {v[10]}")
    return 0 if up_ok and down_ok else 1


if __name__ == "__main__":
    sys.exit(main())
