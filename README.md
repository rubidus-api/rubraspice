[한국어](README.ko.md) | **English** · [Pages](https://rubidus-api.github.io/rubraspice/) · [Releases](https://github.com/rubidus-api/rubraspice/releases/latest) · [Manual](https://rubidus-api.github.io/rubraspice/en/manual/) · [PDF](https://rubidus-api.github.io/rubraspice/download/rubraspice-manual-0.0.3-en.pdf)

# RubraSpice

Native Windows x64 SPICE client written in ISO C23 using vendored [`proven_c_lib`](vendor/proven/VENDORED.md), [`slit_gui_lib`](vendor/slit/VENDORED.md), and direct Win32/WinAPI.

![RubraSpice viewer and floating top toolbar](screenshots/viewer-toolbar.png)

## Features

- **Minimal native footprint**: Single statically linked Windows x64 executable (`rubraspice.exe`) with zero GTK, GLib, GStreamer, `spice-client-glib`, or external DLL dependencies.
- **Security-first SPICE transport**: RedLink v2.2 with 1024-bit RSA-OAEP-SHA1 ticket authentication, verified TLS by default (with CA PEM support; plaintext requires explicitly unchecking TLS), password-free `rubraspice.ini` saved beside the executable, and immediate memory wiping (`proven_mem_wipe` / `SecureZeroMemory`) after handshake.
- **Image & stream decoders**: Clean-room MIT software decoders for `BITMAP`, `LZ_RGB`, `GLZ`, `LZ4`, and `QUIC`, Windows Imaging Component (`WIC`) JPEG/MJPEG decoding, and a dynamic `mfplat.dll` Media Foundation MFT hook for `H.264` / `VP8` / `VP9`.
- **Win32 GDI viewer & SlitGUI interface**: Per-Monitor v2 DPI awareness, saved connection manager panel, masked password modal, `StretchDIBits` scaling (`Fit` or `1:1`), fullscreen mode (`Ctrl+Alt+Enter`), custom guest `HCURSOR` sync, `WH_KEYBOARD_LL` XT Set 1 key forwarding (incl. `Win`, `Alt+Tab`, `Alt+F4`, Hangul/Hanja, `Ctrl+Alt+End` for `Ctrl+Alt+Del`), stuck-key release on focus loss, `Ctrl+Alt+F12` capture toggle, single-line child toolbar, and a `[YY-MM-DD HH:MM:SS]` multiline Log viewer (`Log`).

## Download & Usage

Download the single standalone executable (`rubraspice-0.0.3-win-x64.exe`, or `rubraspice.exe`) from [GitHub Releases](https://github.com/rubidus-api/rubraspice/releases/latest) and run it directly — no archive extraction, installer, or extra DLLs are needed. Saved connections are stored in `rubraspice.ini` beside the executable.

![RubraSpice Connections panel](screenshots/connections-panel.png)

1. Enter or select a SPICE endpoint in the **Connections** panel (`Host`, `Port`, `Verify TLS`, optional `CA PEM`) and optionally click **Save Profile** (or **Log** to inspect diagnostics).
2. Click **Connect** and enter the SPICE ticket password (or leave blank if unpassworded).
3. Use the top SlitGUI toolbar for **Pin**, **Fullscreen (`Ctrl+Alt+Enter`)**, **Ctrl+Alt+Del (`Ctrl+Alt+End`)**, **Fit**, **Capture (`Ctrl+Alt+F12`)**, **Log**, and **Disconnect**.

## Current Scope

- **Supported**: SPICE ticket password auth (`SPICE_COMMON_CAP_AUTH_SPICE`), verified TLS or opt-in plaintext TCP, Main / Display / Cursor / Inputs channels, `BITMAP` / `LZ_RGB` / `LZ_PLT` / `LZ4` / `QUIC` / WIC JPEG decoding, stage-accurate failure diagnostics and timestamped Log window.
- **Deferred / Unverified in `v0.0.3`**: SASL / Kerberos authentication, guest agent (`vdagent` clipboard / dynamic resize / file transfer), audio, USB / smartcard redirection, and runtime testing against live Media Foundation H.264/VP8/VP9 streams.

## Architecture

- **Core (`src/core/`)**: Portable C23 SPICE protocol, RedLink/RSA-OAEP-SHA1/TLS transport, Main/Display/Cursor/Inputs state, checked surface geometry (`rs_surface_validate`), XT scancode + tracker, and INI profiles (`rs_profiles`) — tested on Linux under ASan/UBSan.
- **Software codecs (`src/codec/`)**: Clean-room BITMAP, LZ/GLZ, and QUIC decoders plus codec routing (`rs_codec.h`).
- **Windows frontend (`src/win/`)**: Direct Win32/WinAPI DPI-aware viewer, WIC/MF decoders (`win_codec.c`), thread-per-channel SPICE worker engine (`win_session.c`), and SlitGUI connection list & top toolbar (`win_ui.c`).
- **Base stack (`vendor/proven/`, `vendor/slit/`)**: Vendored `proven_c_lib` `v0.136.0` and `slit_gui_lib` `v0.0.3` (`cbc1838`).

## Build and Test

Bootstrap the `nob` driver once, then build and test:

```sh
cc nob.c -o nob
./nob test                   # Linux ASan + UBSan core test suite
./nob build -target windows  # Cross-compile build/windows/rubraspice.exe via MinGW-w64
sh scripts/dist.sh           # Stage standalone Windows x64 .exe + SHA256SUMS into dist/
```

Requires a C23 compiler (`gcc`/`clang` on Linux, `x86_64-w64-mingw32-gcc` for Windows x64; MSVC is not supported by `proven_c_lib`).

## Documentation

- [Documentation Index](docs/manual/README.md) · [English Manual](docs/manual/en/README.md) · [한국어 매뉴얼](docs/manual/ko/README.md)
- Online HTML & PDF: [rubidus-api.github.io/rubraspice/](https://rubidus-api.github.io/rubraspice/)

## License

MIT License — see [LICENSE](LICENSE). Third-party notices for vendored libraries are in [`vendor/proven/THIRD_PARTY_NOTICES.md`](vendor/proven/THIRD_PARTY_NOTICES.md) and [`vendor/slit/LICENSE`](vendor/slit/LICENSE).
