[한국어](README.ko.md) | **English** — **RubraSpice v0.2.24** — [Pages](https://rubidus-api.github.io/rubraspice/) — [EXE(x64)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-0.2.24-win-x64.exe) · [CLI(x64)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-cli-0.2.24-win-x64.exe) · [Linux(x64)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-cli-0.2.24-linux-x86_64) · [PDF(en)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-manual-0.2.24-en.pdf) · [PDF(ko)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-manual-0.2.24-ko.pdf)

# RubraSpice

Native Windows x64 SPICE client written in ISO C23 using vendored [`proven_c_lib`](vendor/proven/VENDORED.md), [`slit_gui_lib`](vendor/slit/VENDORED.md), and direct Win32/WinAPI.

![RubraSpice viewer and floating top toolbar](screenshots/viewer-toolbar.png)

## Background

Native Windows x64 SPICE client written in ISO C23 using vendored `proven_c_lib`, `slit_gui_lib`, and direct Win32/WinAPI.

## Features

- **Minimal native footprint**: Single statically linked Windows x64 executable (`rubraspice.exe`) with zero GTK, GLib, GStreamer, `spice-client-glib`, or external DLL dependencies.
- **Security-first SPICE transport**: RedLink v2.2 with 1024-bit RSA-OAEP-SHA1 ticket authentication and SPICE `AUTH_SASL` (Windows SSPI Kerberos `GSSAPI` SSO/explicit credentials, RFC 4752 / RFC 4422 SSF framing, and `PLAIN`-over-TLS), verified TLS by default (with CA PEM support; plaintext requires explicitly unchecking TLS), password-free `rubraspice.ini` saved beside the executable, and immediate memory wiping (`proven_mem_wipe` / `SecureZeroMemory`) after handshake.
- **Display, codec & audio pipeline**: Direct3D 11 / DXGI hardware swapchain presenter (`d3d11.dll` / `d3dcompiler_47.dll` loaded dynamically with automatic `WARP` -> Win32 `GDI` fallback and optional GPU `NV12 -> BGRA` shader), clean-room MIT software decoders for `BITMAP`, `LZ_RGB`, `GLZ` (full multi-surface dictionary), `LZ4`, and `QUIC`, Windows Imaging Component (`WIC`) JPEG/MJPEG decoding, Media Foundation stream decoding (`H.264` / `VP8` / `VP9` / `HEVC`, announced to the server and preferred over MJPEG, with `[Video]` log lines that tell whether the server has GStreamer encoders), and SPICE `Playback`/`Record` audio via WASAPI, compressed with the built-in `libopus` (PCM where the server has no Opus).
- **Win32 GDI viewer & SlitGUI interface**: Per-Monitor DPI v2 across all windows with 3-mode Host <-> Guest HiDPI sync (`hidpi_sync`), multi-monitor guest display windows (up to 4 heads), saved connection manager panel with **Settings** and **Messages**, masked password modal, 5 display scaling modes (`Fit`, `1:1` scrolled, `Stretch`, `Integer`, `Auto-Resize`), fullscreen mode (`Ctrl+Alt+Enter`), custom guest `HCURSOR` sync, `WH_KEYBOARD_LL` XT Set 1 passthrough input (**Key**, `Ctrl+Alt+F12`), live `vdagent` clipboard sync (**M** menu), native `GetOpenFileNameW` file upload (**M** menu) + drag-and-drop, guest-sent file receive (configurable `off`/`ask`/`auto` download policy + MOTW), shared folder WebDAV (`spice-webdavd`, **M** menu), PC/SC Smartcard (`winscard.dll`), USB redirection (`usbredir` + optional `daynix/UsbDk` Apache-2.0 runtime), live bandwidth & codec **Session Info**, and a separate `[YY-MM-DD HH:MM:SS]` **Messages & Log** window.

## Download & Usage

Download the single standalone executable (`rubraspice-0.2.24-win-x64.exe`, or `rubraspice.exe`) from [GitHub Releases](https://github.com/rubidus-api/rubraspice/releases/latest) and run it directly — no archive extraction, installer, or extra DLLs are needed. Saved profiles and `[settings]` are stored in `rubraspice.ini` beside the executable. USB redirection optionally uses the open-source [`daynix/UsbDk`](https://github.com/daynix/UsbDk) (Apache-2.0) filter driver if installed on Windows (download [`UsbDk_1.0.22_x64.msi`](https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi) and run it yourself; **Get UsbDk...** in the **USB Devices...** dialog shows the steps with the link and a copy button).
For scripts and automation, the command-line runner is a separate download on the same page: `rubraspice-cli-0.2.24-win-x64.exe` (Windows 10 1903 or newer, and 11) or `rubraspice-cli-0.2.24-linux-x86_64` (Linux x86-64, glibc 2.34 or newer). Each is a bare executable, not inside any archive. See [manual chapter 6](docs/manual/en/guide/06-command-line-runner.md). AI apps can use it as an MCP server (`--mcp`), and for AI agents with a shell there is a [skill document](docs/skills/rubraspice-cli/SKILL.md).


![RubraSpice Connections panel](screenshots/connections-panel.png)

1. Enter or select a SPICE endpoint in the **Connections** panel (`Host`, `Port`, `Verify TLS`, optional `CA PEM` via **Browse...**) and optionally click **Save Profile**, **Settings**, or **Messages**.
2. Click **Connect** and enter the SPICE ticket password (or leave blank if unpassworded).
   For a server behind your router's VPN, **Import .conf...** attaches the VPN client configuration (the `.conf` file the router gives you; see [Tunnel](docs/manual/en/guide/03-profiles-and-security.md#wireguard-tunnel)) to the profile, stored encrypted with a password you choose (Argon2id + XChaCha20-Poly1305); RubraSpice then reaches the server through its own built-in tunnel, with no VPN adapter and no administrator rights, asking that password at each Connect.
3. Use the compact top toolbar: **Pin**, **Fit** *(screen mode menu: fit, 1:1, stretch, integer zoom, guest resolution follows the window, fixed guest resolution, keep aspect ratio when resizing)*, **F**/**W** *(Fullscreen / back to Window)*, **Size** *(window to the guest screen)*, **Res.** *(Display & Resolution)*, **M** *(menu: Passthrough Input `Ctrl+Alt+F12`, `Ctrl+Alt+Del`, clipboard sync, upload, shared and received folders, USB, Always on Top, Session Info, Messages & Log, Settings, Guest Setup help)*, and **✕** *(Disconnect)*.

## Current Scope

- **Supported (`v0.2.24`)**: SPICE ticket password (`AUTH_SPICE`) and SASL (`AUTH_SASL`: SSPI Kerberos `GSSAPI` + `PLAIN`-over-TLS), verified TLS or opt-in plaintext TCP, Direct3D 11 / DXGI presentation (`auto`/`d3d11`/`gdi`, GPU `NV12 -> BGRA`) with GDI fallback, Main / Display (up to 4 monitors) / Cursor / Inputs channels, `vdagent` clipboard sync, file upload/download, HiDPI & `MONITORS_CONFIG` resolution control, Audio (`Playback`/`Record`), Shared Folder WebDAV (`spice-webdavd`), Smartcard (PC/SC), USB redirection (`UsbDkHelper.dll`), `BITMAP` / `LZ_RGB` / `LZ_PLT` / `GLZ` / `LZ4` / `QUIC` / WIC JPEG decoding, live bandwidth/codec diagnostics, and separate timestamped **Messages & Log** window.
- **Virgl 3D guests (QEMU `gl=on` with a port, spice-server 0.16)**: arrive as an H.264, VP8 or VP9 stream, which the client decodes like any other. Tested with a spice-server whose GPU buffers were simulated, not yet with a real GPU.

## Architecture

- **Core (`src/core/`)**: Portable C23 SPICE protocol, RedLink/RSA-OAEP-SHA1/TLS transport + bandwidth meter (`rs_spice_conn`), SASL/RFC 4422 SSF engine (`rs_sasl`), Display state & pixmap cache (`rs_display`), Inputs/XT scancodes & viewport scaling (`rs_inputs`), Cursor state (`rs_cursor`), Audio/WebDAV/Smartcard/USBRedir codecs (`rs_audio`, `rs_opus`, `rs_webdav`, `rs_smartcard`, `rs_usbredir`), INI profiles & global settings (`rs_profiles`, `rs_settings`), and `vdagent` framing (`rs_vdagent`) — 11 test groups passing under Linux ASan/UBSan and native Windows 11 x64.
- **Software codecs (`src/codec/`)**: Clean-room BITMAP, LZ/GLZ, and QUIC decoders.
- **Windows frontend (`src/win/`)**: Direct3D 11 / DXGI presenter (`win_d3d11.c`), Win32 Per-Monitor v2 DPI viewer & multi-monitor windows (`win_viewer_sub.c`), SSPI Kerberos/SASL provider (`win_sasl.c`), WIC/MF/D3D11 decoders (`win_codec.c`), WASAPI audio (`win_audio.c`), WebDAV jail server (`win_webdav.c`), PC/SC Smartcard (`win_smartcard.c`), dynamic `UsbDkHelper.dll` loader & picker (`win_usbdk.c`, `win_usb_dlg.c`), worker engine (`win_session.c`), **Res.** / **Settings** / **Info** / **Messages & Log** windows, and compact SlitGUI interface (`win_ui.c`).
- **Base stack (`vendor/proven/`, `vendor/slit/`)**: Vendored `proven_c_lib` `v0.151.1` (`098d55c2`) and `slit_gui_lib` `v0.0.16` (`19e3ca9`).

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

## Copyright and license

MIT License — see [LICENSE](LICENSE). Third-party notices are summarized in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) (see also [`vendor/proven/THIRD_PARTY_NOTICES.md`](vendor/proven/THIRD_PARTY_NOTICES.md) and [`vendor/slit/LICENSE`](vendor/slit/LICENSE)).
