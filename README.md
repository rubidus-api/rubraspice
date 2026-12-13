[한국어](README.ko.md) | **English** · [Pages](https://rubidus-api.github.io/rubraspice/) · [Releases](https://github.com/rubidus-api/rubraspice/releases/latest) · [Manual](https://rubidus-api.github.io/rubraspice/en/manual/) · [PDF](https://rubidus-api.github.io/rubraspice/download/rubraspice-manual-0.0.2-en.pdf)

# RubraSpice

Native Windows x64 SPICE client written in ISO C23 using vendored [`proven_c_lib`](vendor/proven/VENDORED.md), [`slit_gui_lib`](vendor/slit/VENDORED.md), and direct Win32/WinAPI.

![RubraSpice viewer and floating top toolbar](screenshots/viewer-toolbar.png)

## Features

- **Minimal native footprint**: Static Windows x64 binary (`rubraspice.exe`) with zero GTK, GLib, GStreamer, or `spice-client-glib` dependencies.
- **Security-first SPICE transport**: RedLink v2.2 with 1024-bit RSA-OAEP-SHA1 ticket authentication, verified TLS by default (with CA PEM support; plaintext requires explicitly unchecking TLS), password-free `%APPDATA%\RubraSpice\profiles.ini`, and immediate memory wiping (`proven_mem_wipe` / `SecureZeroMemory`) after handshake.
- **Image & stream decoders**: Clean-room MIT software decoders for `BITMAP`, `LZ_RGB`, `GLZ`, `LZ4`, and `QUIC`, Windows Imaging Component (`WIC`) JPEG/MJPEG decoding, and a dynamic `mfplat.dll` Media Foundation MFT hook for `H.264` / `VP8` / `VP9`.
- **Win32 GDI viewer & SlitGUI interface**: Per-Monitor v2 DPI awareness, saved connection manager panel, masked password modal, `StretchDIBits` scaling (`Fit` or `1:1`), custom guest `HCURSOR` sync, XT Set 1 keyboard forwarding (including Korean Hangul/Hanja keys), stuck-key release on focus loss, `Ctrl+Alt+F12` capture toggle, and a pinnable/auto-hiding top floating toolbar.

## Download & Usage

Download `rubraspice-0.0.2-win-x64.zip` from [GitHub Releases](https://github.com/rubidus-api/rubraspice/releases/latest), extract it, and launch `rubraspice.exe`.

![RubraSpice Connections panel](screenshots/connections-panel.png)

1. Enter or select a SPICE endpoint in the **Connections** panel (`Host`, `Port`, `Verify TLS`, optional `CA PEM`) and optionally click **Save Profile**.
2. Click **Connect** and enter the SPICE ticket password (or leave blank if unpassworded).
3. Use the top SlitGUI toolbar for **Pin Bar**, **Ctrl+Alt+Del**, **Fit**, **Capture (`Ctrl+Alt+F12`)**, and **Disconnect**.

## Current Scope

- **Supported**: SPICE ticket password auth (`SPICE_COMMON_CAP_AUTH_SPICE`), verified TLS or opt-in plaintext TCP, Main / Display / Cursor / Inputs channels, `BITMAP` / `LZ_RGB` / `LZ4` / `QUIC` / WIC JPEG decoding.
- **Deferred / Unverified in `v0.0.2`**: SASL / Kerberos authentication, guest agent (`vdagent` clipboard / dynamic resize), audio, USB / smartcard redirection, and runtime testing against live Media Foundation H.264/VP8/VP9 streams.

## Architecture

- **Core (`src/core/`)**: Portable C23 SPICE protocol, RedLink/RSA-OAEP-SHA1/TLS transport, Main/Display/Cursor/Inputs state, checked surface geometry (`rs_surface_validate`), XT scancode + tracker, and INI profiles (`rs_profiles`) — tested on Linux under ASan/UBSan.
- **Software codecs (`src/codec/`)**: Clean-room BITMAP, LZ/GLZ, and QUIC decoders plus codec routing (`rs_codec.h`).
- **Windows frontend (`src/win/`)**: Direct Win32/WinAPI DPI-aware viewer, WIC/MF decoders (`win_codec.c`), thread-per-channel SPICE worker engine (`win_session.c`), and SlitGUI connection list & top toolbar (`win_ui.c`).
- **Base stack (`vendor/proven/`, `vendor/slit/`)**: Vendored `proven_c_lib` `v0.136.0` and `slit_gui_lib` (`cd11ed7`).

## Build and Test

Bootstrap the `nob` driver once, then build and test:

```sh
cc nob.c -o nob
./nob test                   # Linux ASan + UBSan core test suite
./nob build -target windows  # Cross-compile build/windows/rubraspice.exe via MinGW-w64
sh scripts/dist.sh           # Package Windows x64 zip + SHA256SUMS into dist/
```

Requires a C23 compiler (`gcc`/`clang` on Linux, `x86_64-w64-mingw32-gcc` for Windows x64; MSVC is not supported by `proven_c_lib`).

## Documentation

- [Documentation Index](docs/manual/README.md) · [English Manual](docs/manual/en/README.md) · [한국어 매뉴얼](docs/manual/ko/README.md)
- Online HTML & PDF: [rubidus-api.github.io/rubraspice/](https://rubidus-api.github.io/rubraspice/)

## License

MIT License — see [LICENSE](LICENSE). Third-party notices for vendored libraries are in [`vendor/proven/THIRD_PARTY_NOTICES.md`](vendor/proven/THIRD_PARTY_NOTICES.md) and [`vendor/slit/LICENSE`](vendor/slit/LICENSE).
