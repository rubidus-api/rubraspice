# Vendored proven_c_lib

A copied snapshot of `proven_c_lib` (MIT License). Do not edit files here. If a defect is found or a feature is missing, report it upstream and resync from a released tag.

- Snapshot: release tag `v0.136.0` (public commit `e31301a4`), taken `2026-12-13`, MIT License.
- Libraries taken:
  - `proven_base`: `include/`, `src/`, `platform/`
  - `proven_crypto`: `crypto/` (AEAD, AES, SHA-2, HMAC, X25519/ECDH, Ed25519/ECDSA/RSA, DER, X.509)
  - `proven_codec`: `codec/` (DEFLATE, Zstandard, Brotli), required by `proven_net`
  - `proven_net`: `net/` (sockets, event loop, TLS 1.3/1.2, HTTP, WebSocket)
  - `nob.h`: build-driver header included by `nob.c`
  - `LICENSE` and `THIRD_PARTY_NOTICES.md`
- Not included yet: `math/`, `locale/`, `regex/`.
- Include paths: `include`, `platform`, `crypto/include`, `crypto/platform`, `codec/include`, `codec/platform`, `net/include`, `net/platform`.
- POSIX compile flags: `-D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L`.
- Windows MinGW-w64 compile/link flags: `-D_WIN32_WINNT=0x0A00` and `-static -lwinpthread -lbcrypt -lws2_32 -lcrypt32`.
