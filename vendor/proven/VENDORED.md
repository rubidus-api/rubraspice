# Vendored proven_c_lib

A copied snapshot of `proven_c_lib` (MIT License). Do not edit files here. If a defect is found or a feature is missing, report it upstream and resync from a released tag.

- Snapshot: release `v0.151.1` (release commit `098d55c2`, from `git archive`; the same files as in the published `proven_c_lib-v0.151.1.zip`), taken `2026-12-27`, MIT License.
- Libraries taken:
  - `proven_base`: `include/`, `src/`, `platform/`
  - `proven_io`: `io/` (streams, files, sysio, console), required by `proven_net`
  - `proven_fs`: `fs/` (paths, files, directories, `fs_ops`), required by `proven_io` since `v0.138.0`
  - `proven_fmt`: `fmt/` (formatting, scanning, records), required by `proven_io`
  - `proven_float`: `float/` (floating-point formatting), required by `proven_fmt`
  - `proven_crypto`: `crypto/` (AEAD incl. XChaCha20-Poly1305, AES, SHA-2, BLAKE2s/BLAKE2b, Argon2id, HMAC/HKDF, X25519/ECDH, ML-KEM, Ed25519/ECDSA/RSA, DER, X.509)
  - `proven_codec`: `codec/` (DEFLATE, Zstandard, Brotli), required by `proven_net`
  - `proven_net`: `net/` (sockets, event loop, TLS 1.3/1.2, HTTP, WebSocket)
  - `nob.h`: build-driver header included by `nob.c`
  - `LICENSE` and `THIRD_PARTY_NOTICES.md`
- Not included yet: `math/`, `locale/`, `regex/`, `proc/`. The three `.S` files of `crypto/platform/` are not compiled (`PROVEN_CRYPTO_ASM` is not set), so the C code is used.
- Include paths: `include`, `platform`, `io/include`, `fs/include`, `fs/platform`, `fmt/include`, `float/include`, `crypto/include`, `crypto/platform`, `codec/include`, `codec/platform`, `net/include`, `net/platform`.
- POSIX compile flags: `-D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L`.
- Windows MinGW-w64 compile/link flags: `-D_WIN32_WINNT=0x0A00` and `-static -lwinpthread -lbcrypt -lws2_32 -lcrypt32`.
