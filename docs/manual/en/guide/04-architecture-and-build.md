# Architecture and Build

RubraSpice separates platform-independent C23 protocol logic from Win32 platform code so the entire core builds and runs under Linux ASan+UBSan as well as MinGW-w64 Windows x64.

## Directory Layout

| Path | Role |
|---|---|
| `src/core/` | Portable ISO C23 SPICE core: RedLink, RSA-OAEP-SHA1, TLS/TCP framing & bandwidth meter (`rs_spice_conn`), SASL/RFC 4422 SSF (`rs_sasl`), Display state & pixmap cache (`rs_display`), Inputs/viewport scaling (`rs_inputs`), Cursor state (`rs_cursor`), Audio/WebDAV/Smartcard/USBRedir codecs (`rs_audio`, `rs_opus`, `rs_webdav`, `rs_smartcard`, `rs_usbredir`), INI profiles & global settings (`rs_profiles`, `rs_settings`), and `vdagent` framing (`rs_vdagent`), video stream codec negotiation (`rs_video`). Contains zero `<windows.h>`. |
| `src/codec/` | Clean-room MIT software decoders (`rs_img_bitmap.c`, `rs_img_lz.c`, `rs_img_quic.c`). |
| `src/win/` | Direct Win32/WinAPI Per-Monitor v2 frontend: Direct3D 11 / DXGI swapchain presenter (`win_d3d11.c`), dynamic SSPI Kerberos (`win_sasl.c`), WIC/MF & GPU NV12 decoders (`win_codec.c`), WASAPI audio (`win_audio.c`), secondary monitor viewers (`win_viewer_sub.c`), WebDAV jail (`win_webdav.c`), PC/SC Smartcard (`win_smartcard.c`), dynamic `UsbDkHelper.dll` loader & picker (`win_usbdk.c`, `win_usb_dlg.c`), worker engine (`win_session.c`), **Messages & Log** (`win_log.c`), **Session Info** (`win_info.c`), **Guest Setup** help (`win_guest_help.c`, pages in `win_guest_help_text.c`), **Res.** & **Settings** dialogs (`win_res_dlg.c`, `win_settings_dlg.c`), SlitGUI UI (`win_ui.c`), DPI entry (`win_main.c`). |
| `vendor/proven/` | Vendored `proven_c_lib` `v0.151.1` (`098d55c2`, MIT): checked math, allocators, counted strings (RFC-0077), split `io`/`fmt`/`float` modules (RFC-0076), deflate, crypto, sockets, and TLS. |
| `vendor/slit/` | Vendored `slit_gui_lib` `v0.0.16` (`19e3ca9`, MIT): lightweight text-span Win32 GDI UI engine (`SLIT_GUI_PANEL`, `SLIT_GUI_CHILD`, `SLIT_GUI_TIGHT`, runtime theme API). |
| `vendor/opus/` | The part of `libopus` 1.6.1 (BSD-3-Clause) that encodes and decodes sound. |
| `tests/` | 11 unit/adversarial test groups under ASan+UBSan (`test_core`, `test_p1..p4`, `test_audio`, `test_multimon`, `test_webdav_scard`, `test_usbredir`, `test_sasl`, `test_security`) plus optional live SPICE checks. |

## Thread-Per-Channel Session Model

Because `proven_tls_transport` state is not shared concurrently across threads for simultaneous reads and writes, `win_session.c` assigns one dedicated worker thread per connected SPICE channel (`Main`, `Display`, `Cursor`, `Inputs`):

```c
// Inputs thread owns inp_ch exclusively; GUI thread enqueues commands under input_lock.
rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_DOWN, .u1 = scancode };
rs_win_session_enqueue_input(sess, &cmd);
```

## Building From Source

All targets compile cleanly with `-std=c23 -Wall -Wextra -Werror` via `nob.c`:

```sh
cc nob.c -o nob
./nob test                   # Linux ASan+UBSan core, codec, input, cursor, and TLS tests
./nob build -target windows  # Windows x64 cross-build via x86_64-w64-mingw32-gcc
./nob test -target windows   # Produces build/windows/rubraspice-tests.exe
sh scripts/dist.sh           # Stages dist/rubraspice-<ver>-win-x64.exe + SHA256SUMS
```

Requires a C23 toolchain (`gcc` or `clang` on Linux, `x86_64-w64-mingw32-gcc` for Windows x64 cross-compilation; MSVC is not supported by `proven_c_lib`).

## Third-Party Software

The executables contain `libopus`, under this license:

```text
Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic,
                    Jean-Marc Valin, Timothy B. Terriberry,
                    CSIRO, Gregory Maxwell, Mark Borgerding,
                    Erik de Castro Lopo, Mozilla, Amazon

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of Internet Society, IETF or IETF Trust, nor the
names of specific contributors, may be used to endorse or promote
products derived from this software without specific prior written
permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

Opus is subject to the royalty-free patent licenses which are
specified at:

Xiph.Org Foundation:
https://datatracker.ietf.org/ipr/1524/

Microsoft Corporation:
https://datatracker.ietf.org/ipr/1914/

Broadcom Corporation:
https://datatracker.ietf.org/ipr/1526/
```
