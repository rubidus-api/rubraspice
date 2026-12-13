# Changelog

All notable changes to this project will be documented in this file.

This project follows Keep a Changelog.

## [0.0.2] - 2026-12-13

### Added

- Multi-size Rubra-style application icon (`src/win/rubraspice.ico`, `src/win/rubraspice.rc`, `ops/doc-src/icon.svg`, `ops/scripts/make-icon.py`) embedded into `rubraspice.exe` via `windres` and applied to the Connections panel, password modal, and Viewer window (`WNDCLASSEXW` / `WM_SETICON`).
- Real Windows 11 UI screenshots embedded across `README.md`, `README.ko.md`, bilingual manuals, PDFs, and GitHub Pages.

### Fixed

- SlitGUI floating/pinned top viewer toolbar layout (`SLIT_GUI_POPUP`, 38 DIPs height), window titlebar text assignment (`SetWindowTextW`), and workarea-centered viewer placement (`1040x680` clamped to screen workarea).

## [0.0.1] - 2026-12-13

### Added

- Native Windows x64 SPICE client (`rubraspice.exe`) written in ISO C23 using vendored [`proven_c_lib`](vendor/proven/VENDORED.md) (`v0.136.0`), [`slit_gui_lib`](vendor/slit/VENDORED.md) (`cd11ed7`), and direct Win32/WinAPI (`src/win/*`).
- Portable SPICE protocol core (`src/core/*`) and software image decoders (`src/codec/*`):
  - RedLink v2.2 handshake, 1024-bit RSA-OAEP-SHA1 ticket authentication, mandatory TLS by default (with explicit opt-in plaintext option), and framing-safe non-blocking polling (`rs_spice_channel_poll_msg`).
  - Multi-channel client state for Main, Display, Cursor, and Inputs (`SURFACE_CREATE`, `DRAW_COPY`/`FILL`/`COPY_BITS`/clipping/pixmap cache, `BITMAP`/`LZ`/`GLZ`/`LZ4`/`QUIC`, `ALPHA`/`MONO`/`COLOR32` cursors with 32-slot / 4 MiB cache, XT Set 1 scancodes incl. Korean Hangul/Hanja, focus-loss stuck-key release, and `Ctrl+Alt+Del`).
  - Password-free INI connection profile store (`%APPDATA%\RubraSpice\profiles.ini`).
- Windows built-in codec integration (`src/win/win_codec.c`): WIC (`IWICImagingFactory`) JPEG -> BGRA decoder and dynamic `mfplat.dll` Media Foundation MFT hook (`H.264`/`VP8`/`VP9` -> `NV12` -> `BGRX`, `MJPEG` via WIC).
- Direct Win32/GDI viewer + SlitGUI interface (`src/win/win_ui.c`): Per-Monitor v2 DPI awareness, saved connection manager panel, masked password modal (volatile memory wiped immediately after auth), `StretchDIBits` letterboxed presenter, custom `HCURSOR` synchronization, `Ctrl+Alt+F12` capture toggle, and pinnable/auto-hiding top floating toolbar.
- Offline Linux ASan/UBSan test suite (`./nob test`), MinGW-w64 cross-build (`./nob build -target windows`), bilingual English/Korean manuals (`docs/manual/`), and GitHub Pages documentation site.
