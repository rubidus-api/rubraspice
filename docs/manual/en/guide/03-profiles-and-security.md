# Profiles and Security

RubraSpice enforces strict separation between durable connection configuration and volatile credentials.

## Saved Profile Format

Connection profiles are stored in `rubraspice.ini` in the same folder as the running executable:

```ini
[office-vm]
host=spice.example.internal
port=5900
tls=1
ca_path=C:\certs\spice-ca.pem
```

- Up to `32` profiles are supported (`RS_MAX_PROFILES`).
- Profile names reject control characters, `[`, `]`, and `=`; hosts reject whitespace and control bytes; ports require `1..65535`.
- Unknown keys—including any hand-edited `password=` line—are ignored by `rs_profiles_parse` and never rewritten by `rs_profiles_format`.
- No password or SPICE ticket is ever accepted on the command line.

## Transport & Surface Guardrails

- **Verified TLS by Default**: When `tls=1`, RubraSpice validates the peer certificate chain against the supplied CA PEM and checks the server hostname (`PROVEN_ERR_UNTRUSTED` and `PROVEN_ERR_NAME_MISMATCH` fail closed with no plaintext fallback).
- **Plaintext Opt-In**: Plaintext TCP is only attempted when **Verify TLS** is explicitly unchecked in the profile.
- **Bounds Before Allocation**: All RedLink replies, SPICE messages (`max_msg_bytes`), surface dimensions (`rs_surface_validate` with `PROVEN_CKD_*` checked arithmetic), and cursor dimensions (`1..256`) are validated before heap allocation or surface copy.

## Current Scope and Limitations

- **Authentication**: Supports RedLink v2.2 with SPICE ticket password (`RSA-OAEP-SHA1`). SASL / Kerberos servers are planned after `v0.1.0`.
- **Channels & Agent**: Implements Main, Display (up to 4 monitors), Cursor, Inputs, SPICE `vdagent` (clipboard UTF-8 sync, file upload/download with selectable `off`/`ask`/`auto` download policy and MOTW tagging, HiDPI sync, and `MONITORS_CONFIG`), Audio (`Playback` / `Record`), Shared Folder WebDAV (`spice-webdavd`), Smartcard (`winscard.dll`), and USB redirection (`usbredir` 1.x + dynamic `UsbDkHelper.dll`).
- **Path & Execution Jails**: WebDAV file operations canonicalize relative paths, reject symlink/reparse traversal (`FILE_FLAG_OPEN_REPARSE_POINT`), and stay confined inside the configured `shared_dir`. `UsbDkHelper.dll` and `winscard.dll` are loaded only from explicit trusted system paths (`LOAD_LIBRARY_SEARCH_SYSTEM32`), and `daynix/UsbDk` (Apache-2.0) is never installed silently without user confirmation.
- **Codecs**: `BITMAP`, `LZ_RGB`, `GLZ`, `LZ4`, and `QUIC` software paths, Windows WIC JPEG decoding, and Windows 11 `MSOpusDecoder` audio MFT are verified; Media Foundation (`H.264`/`VP8`/`VP9`) video decoding compiles and links cleanly against `mfplat.dll` / `mfuuid` but awaits live video-stream server coverage.
