# Viewer and Controls

Once authenticated, RubraSpice hides the Connections panel and opens a Per-Monitor v2 DPI-aware viewer window presenting the guest display through Direct3D 11 / DXGI (with automatic WARP and Win32 GDI `StretchDIBits` fallback, selectable via `renderer=auto|d3d11|gdi` in **Global Settings**).

![RubraSpice viewer rendering a remote workstation desktop beneath the compact SlitGUI top toolbar](../../../../screenshots/viewer-toolbar.png)

## Top Toolbar

A compact 8-control `slit_gui_lib` child toolbar sits at the top edge of the viewer window (4 checkboxes + 4 buttons, with row-by-row wheel scrolling when wrapped in narrow windows):

| Control | Behaviour |
|---|---|
| **Pin** | Pinned by default (`34` DIPs top inset; disabled in Fullscreen). When unpinned, moving the pointer to the top `6` pixels reveals the centered floating bar. |
| **Fit** | Toggles aspect-preserving scaling (`Fit`) vs unscaled `1:1` pixels with scrollbars; additional scaling modes (`Stretch`, `Integer`, `Auto-Resize Guest`) live in **Res.** |
| **Key** | **Passthrough Input (`Ctrl+Alt+F12`)**: locks the pointer inside the viewer and forwards `Win`, `Alt+Tab`, `Alt+Esc`, `Alt+F4`, `PrintScreen`, and all guest keys via foreground `WH_KEYBOARD_LL`. Hover for full shortcut reference. |
| **Clip.** | Live `vdagent` clipboard indicator and toggle (disabled/unchecked when guest `vdagent` is offline; active/paused when connected, with bidirectional/one-way direction configurable in **Settings**). |
| **Disconnect** | Sends release-all for pressed keys/buttons, stops worker threads, closes all SPICE channels, and returns to the Connections panel. |
| **Res.** | Opens **Display & Resolution** for scaling mode, monitor selector (`1..4`), forced guest resolution (`VD_AGENT_MONITORS_CONFIG` + presets), Fullscreen (`Ctrl+Alt+Enter`), **Ctrl+Alt+Del** (`Ctrl+Alt+End`), **Session Info**, **Messages & Log**, **USB Devices...**, and **Global Settings**. |
| **Up** | Opens the native Windows file picker (`GetOpenFileNameW`) to upload a file to the guest via `vdagent` (you can also drag-and-drop files onto the viewer). |
| **Dn** | Opens the native Windows file browser rooted in your Downloads folder (`rubraspice.ini` `download_dir` or `<exe_dir>\downloads`). |

Guest resolution is displayed in the viewer window title (`RubraSpice — <profile> (WxH)`), while diagnostics and transfer/error entries open in the separate **Messages & Log** window (`[YY-MM-DD HH:MM:SS]`). Live RX/TX bandwidth rates, active renderer (`D3D11`/`WARP`/`GDI`), active auth mechanism (`SPICE Ticket` or `SASL (mech, SSF=...)`), and codec/cache counters are in **Session Info**.

## Multi-Monitor, Audio, Shared Folder, Smartcard, and USB

- **Multi-Monitor**: Up to 4 guest display heads are supported (`win_viewer_sub.c`). Secondary displays open in Per-Monitor DPI v2 viewer windows and negotiate combined virtual desktop bounds via `MONITORS_CONFIG`.
- **Audio (`Playback` / `Record`)**: Streams guest playback and microphone capture over WASAPI using Windows Media Foundation `MSOpusDecoder` (RFC 7845 `OpusHead`) or raw PCM fallback (toggleable in **Global Settings**).
- **Shared Folder & Smartcard**: Shares the configured local directory read-write or read-only over SPICE `spice-webdavd` HTTP/1.1 (`shared_dir`) and bridges local PC/SC smartcard readers via Windows `winscard.dll`.
- **USB Redirection & HiDPI Sync**: **Global Settings** lets you choose Host <-> Guest **HiDPI Sync** (`logical`, `guest_native`, `client_only`). **USB Devices...** lists attached USB devices via `UsbDkHelper.dll` and provides an **Install UsbDk...** terminal prompt when `UsbDk` is not yet installed.

## Keyboard, Mouse, and Cursor

- **Keyboard**: `WM_KEYDOWN` / `WM_SYSKEYDOWN` / `WM_KEYUP` / `WM_SYSKEYUP` messages translate Windows OEM scan codes and extended flags to PC XT Set 1 make/break codes, including the `VK_NUMLOCK` non-extended exception and Korean Hangul (`0xf2`) / Hanja (`0xf1`) keys.
- **Stuck-Key Protection**: `rs_input_tracker_t` tracks every held scancode and mouse button. Switching focus away to another application (`WM_KILLFOCUS` / `WM_ACTIVATE(WA_INACTIVE)`) or pressing **Disconnect** releases all captured state automatically (clicking controls on the child toolbar keeps **Key** active).
- **Mouse & Cursor**: Client pointer coordinates map through `rs_compute_viewport_layout` / `rs_map_client_to_guest_viewport` across all 5 scaling modes in client mouse mode, or send relative `MOUSE_MOTION` deltas when **Key** capture is active. Guest cursor shapes (`ALPHA`, `MONO`, `COLOR32`, plus the 32-slot / 4 MiB cache) convert to native Win32 `HCURSOR` handles.
