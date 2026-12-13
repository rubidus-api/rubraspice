# Changelog

All notable changes to this project will be documented in this file.

This project follows Keep a Changelog.

## [0.0.3] - 2026-12-14

### Added

- Fullscreen mode (`Fullscreen` toolbar toggle and `Ctrl+Alt+Enter` borderless monitor coverage with top-edge hover toolbar reveal) and low-level `WH_KEYBOARD_LL` capture (`rs_win_llhook_to_xt_scancode`, forwarding system keys such as `Win`, `Alt+Tab`, `Alt+Esc`, `Alt+F4`, `PrintScreen`, and Hangul/Hanja; `Ctrl+Alt+End` / `Ctrl+Alt+Insert` and toolbar `Ctrl+Alt+Del` button send guest SAS; `Ctrl+Alt+F12` toggles capture).
- Stage-accurate SPICE and transport error diagnostics (`rs_spice_diag_t`, `rs_spice_format_diag`, `rs_spice_channel_name`, `rs_spice_link_err_name`, `rs_spice_msg_name`, `rs_spice_image_type_name`) distinguishing DNS lookup failures, TCP refused/timeout, TLS cert/hostname/plaintext mismatches, non-SPICE peer banners (`RFB `/VNC, `HTTP`, `SSH-`, TLS-on-plain), version mismatches, `SpiceLinkErr`, SASL-only servers, rejected tickets, and Display/Channel decode errors.
- Thread-safe timestamped Log store (`[YY-MM-DD HH:MM:SS]`) and resizable read-only multiline Win32 `EDIT` Log window (`src/win/win_log.{h,c}`, `Copy All` / `Clear`, accessible from `Log` buttons in both Connections and Viewer toolbar).
- Portable single-file `.exe` distribution (`scripts/dist.sh` emitting stripped `rubraspice-<ver>-win-x64.exe` + `SHA256SUMS`) and beside-executable `rubraspice.ini` (`rs_profiles_sibling_path`, removing `%APPDATA%` / `-lshell32` dependency).

### Changed

- Re-vendored `slit_gui_lib` to `v0.0.3` (`cbc1838`), switched the viewer top toolbar to `SLIT_GUI_CHILD`, and compacted toolbar labels onto a single line without wrapping scrollbars.

### Fixed

- Fixed blank/black screen against live QEMU/TrueNAS SPICE VMs: request `RS_SPICE_IMAGE_COMPRESSION_LZ`, add `DISPLAY_MODE` (`101`), `RS_SPICE_MSG_LIST` (`8`), 16bpp surfaces, `DRAW_TRANSPARENT` (`312`), `LZ_RGBA` / `LZ_PLT` / `JPEG_ALPHA`, 2048-slot pixmap cache, `PROVEN_ERR_AGAIN` idle polling + 15s Display payload timeout, `MAIN_ATTACH_CHANNELS`, and always render fatal `RS_SESS_ERROR` diagnostics on the viewer canvas instead of black surfaces.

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
