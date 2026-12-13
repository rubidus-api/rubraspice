# Architecture and Build

RubraSpice separates platform-independent C23 protocol logic from Win32 platform code so the entire core builds and runs under Linux ASan+UBSan as well as MinGW-w64 Windows x64.

## Directory Layout

| Path | Role |
|---|---|
| `src/core/` | Portable ISO C23 SPICE core: RedLink, RSA-OAEP-SHA1, TLS/TCP framing & bandwidth meter (`rs_spice_conn`), Display state & pixmap cache (`rs_display`), Inputs/viewport scaling (`rs_inputs`), Cursor state (`rs_cursor`), INI profiles & global settings (`rs_profiles`, `rs_settings`), and `vdagent` framing (`rs_vdagent`). Contains zero `<windows.h>`. |
| `src/codec/` | Codec routing (`rs_codec.h`) and clean-room MIT software decoders (`rs_img_bitmap.c`, `rs_img_lz.c`, `rs_img_quic.c`). |
| `src/win/` | Direct Win32/WinAPI frontend: WIC & dynamic Media Foundation decoders (`win_codec.c`), thread-per-channel + `vdagent` worker engine (`win_session.c`), **Messages & Log** (`win_log.c`), **Session Info** (`win_info.c`), **Res.** & **Settings** dialogs (`win_res_dlg.c`, `win_settings_dlg.c`), SlitGUI interface (`win_ui.c`), DPI entry (`win_main.c`). |
| `vendor/proven/` | Vendored `proven_c_lib` `v0.136.0` (MIT): checked math, allocators, length-carried strings, deflate, crypto, sockets, and TLS. |
| `vendor/slit/` | Vendored `slit_gui_lib` `v0.0.3` (`cbc1838`, MIT): lightweight text-span Win32 GDI UI engine (`SLIT_GUI_PANEL` and `SLIT_GUI_CHILD`). |
| `tests/` | Unit tests, negative TLS verification tests, and optional live SPICE protocol checks (`--live-p1`, `--live-p2`, `--live-soak`). |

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
