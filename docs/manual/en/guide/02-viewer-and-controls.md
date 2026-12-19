# Viewer and Controls

Once authenticated, RubraSpice hides the Connections panel and opens a Per-Monitor v2 DPI-aware viewer window presenting the guest display through Direct3D 11 / DXGI (with automatic WARP and Win32 GDI `StretchDIBits` fallback, selectable via `renderer=auto|d3d11|gdi` in **Global Settings**).

![RubraSpice viewer rendering a remote workstation desktop beneath the compact SlitGUI top toolbar](../../../../screenshots/viewer-toolbar.png)

## Top Toolbar

A compact 7-control `slit_gui_lib` child toolbar sits at the top edge of the viewer window (**Pin**, **Fit**, **F**/**W**, **Size**, **Res.**, **M**, **✕**; row-by-row wheel scrolling when wrapped in narrow windows). Less used commands are in the **M** menu (rows marked *M →* below):

| Control | Behaviour |
|---|---|
| **Pin** | Pinned by default (one 28 px row at 100 % scale; disabled in Fullscreen). When unpinned, the toolbar handle (below) opens it; with the handle turned off, moving the pointer to the top `6` pixels reveals the centered floating bar instead. |
| **Fit** | Opens the screen-mode menu: *Fit to Window (Keep Aspect Ratio)*, *1:1 Pixels (Scroll)*, *Stretch to Window*, *Integer Zoom (1x/2x/3x)*, *Guest Resolution Follows the Window* (the guest resolution changes with the window size; needs the guest `vdagent`), *Fixed Guest Resolution...* (opens **Res.**), and the check *Keep Aspect Ratio When Resizing the Window*: dragging a window edge then keeps the guest screen's aspect ratio, and turning it on gives the window that shape at once (greyed in Fullscreen and while the guest follows the window). The choice is saved in `rubraspice.ini`. |
| **F** / **W** | Toggles fullscreen (same as `Ctrl+Alt+Enter`). The label reads **F** (Fullscreen) in a window and **W** (Window) in fullscreen. |
| **Size** | Sizes the window to the guest screen: the guest's own size (1:1) when it fits on the monitor's work area, otherwise the largest size with the same aspect ratio that fits. Disabled in Fullscreen and while the guest follows the window. |
| **Res.** | Opens **Display & Resolution** for scaling mode, monitor selector (`1..4`), forced guest resolution (`VD_AGENT_MONITORS_CONFIG` + presets), Fullscreen (`Ctrl+Alt+Enter`), **Ctrl+Alt+Del** (`Ctrl+Alt+End`), **Session Info**, **Messages & Log**, **USB Devices...**, **Received Files**, and **Global Settings**. |
| **M** | Opens the menu of the remaining commands, grouped: input (*Passthrough Input (Key)*, *Send Ctrl+Alt+Del*, *Redraw Guest Screen*), clipboard and files (*Clipboard Sync*, *Upload Files to the Guest...*, *Open the Shared Folder*, *Open the Received Files Folder*, *Cancel the Active Transfer*), *USB Devices...*, *Always on Top*, and information (*Session Info...*, *Messages & Log...*, *Global Settings...*, *Help: Guest Setup...*). It holds every command of the title bar's window menu, once each. *Redraw Guest Screen* is for a Windows guest that comes back from display sleep black or in pieces (it then redraws only what changes): it sets the guest resolution 8 pixels narrower for a moment and back, so the guest redraws everything. It needs the guest agent and one guest monitor; the guest screen flickers once. |
| **✕** (Disconnect) | Sends release-all for pressed keys/buttons, stops worker threads, closes all SPICE channels, and returns to the Connections panel. |
| *M →* **Passthrough Input (Key)** | **Passthrough Input (`Ctrl+Alt+F12`)**: locks the pointer inside the viewer and forwards `Win`, `Alt+Tab`, `Alt+Esc`, `Alt+F4`, `PrintScreen`, and all guest keys via foreground `WH_KEYBOARD_LL`. Checked in the menu while on. |
| *M →* **Clipboard Sync** | Turns `vdagent` clipboard sync on or off (checked while on; greyed while the guest `vdagent` is offline). The direction (both ways or one way) is set in **Settings**. |
| *M →* **Upload Files to the Guest...** | Opens the native Windows file picker (`GetOpenFileNameW`) to upload a file to the guest via `vdagent` (you can also drag-and-drop files onto the viewer; folders are skipped and the result is shown in **Messages & Log**). The guest `vdagent` chooses where the file lands: the user's Downloads folder (`~/Downloads` on Linux; on Windows since the November 2019 agent, which opens it in Explorer). Older Windows agents use the Desktop; reinstall the guest tools to update. |
| *M →* **Open the Shared Folder** | Opens the WebDAV shared folder (**Settings** → *Enable WebDAV folder sharing* / *Shared folder*) in Explorer. Inside the guest, `spice-webdavd` shows the same folder as a network drive (Windows) or *Spice client folder* (Linux); copy files into it to move them between guest and host. Uncheck *Read-only share* so the guest can write. If sharing is off, the button offers to open **Settings**; changes take effect on the next connection. Files the guest sends on its own are saved to `download_dir` (or `<exe_dir>\downloads`); open that folder with **Res.** → **Received Files** (also in fullscreen) or the window menu → *Open Received Files Folder*. While connected, **Share** opens the folder the guest actually sees; Settings changed since connecting are flagged and apply after reconnecting. |
| *M →* **Messages & Log...** | Opens the **Messages & Log** window. |
| *M →* **Help: Guest Setup...** | Opens **Guest Setup**: a live checklist (refreshed every second) of SPICE `vdagent`, shared folder (WebDAV), audio playback and microphone, plus step-by-step install help: `virtio-win.iso` as a VM CD-ROM → `virtio-win-guest-tools.exe` (virtio drivers, QXL, QEMU guest agent, SPICE `vdagent`), `spice-webdavd` for **Share**, and the Intel HDA sound device for audio. Buttons open the virtio-win and SPICE download pages in the host browser. Also in the window menu → *Guest Setup Help...*. Host-side steps (sound device, shared-folder port on TrueNAS SCALE / libvirt): [Guest and Host Setup](05-guest-and-host-setup.md). |
| *M →* **Always on Top** | Keeps the session window above other windows (checked while on) for this session; it stays on after leaving Fullscreen. |

### Toolbar Handle

When the toolbar is not pinned (and in Fullscreen), a small translucent box with three lines sits on an edge of the viewer: the way to the toolbar for a finger, and for a mouse in Fullscreen.

- **Tap it**: the toolbar opens on that edge, a row on the top or bottom edge, one column on the left or right edge. Tap the box again, tap anywhere on the guest (that tap is not sent to the guest), or use a button, and it closes.
- **Drag it**: it follows the finger or pointer and, on release, snaps to the nearest edge. Its edge and its place along it are kept in `rubraspice.ini` (`toolbar_handle_edge`, `toolbar_handle_pos`).
- The guest under the box cannot be clicked: move the box away. While **Key** holds the pointer inside the guest, release it with `Ctrl+Alt+F12` first.
- **Global Settings** → *Toolbar handle* turns it off (`toolbar_handle=0`), and the top-edge mouse hover takes its place: only one of the two is active. It is hidden while the toolbar is pinned.

Guest resolution is displayed in the viewer window title (`RubraSpice - <profile> (WxH)`), while diagnostics and transfer/error entries open in the separate **Messages & Log** window (`[YY-MM-DD HH:MM:SS]`). Live RX/TX bandwidth rates, active renderer (`D3D11`/`WARP`/`GDI`), active auth mechanism (`SPICE Ticket` or `SASL (mech, SSF=...)`), and codec/cache counters are in **Session Info**.

## Multi-Monitor, Audio, Shared Folder, Smartcard, and USB

- **Multi-Monitor**: Up to 4 guest display heads are supported (`win_viewer_sub.c`). Secondary displays open in Per-Monitor DPI v2 viewer windows and negotiate combined virtual desktop bounds via `MONITORS_CONFIG`. **Res.** → *Monitors* sets how many the guest uses (needs the guest agent; a Windows guest with one QXL device has one). *Monitor windows* chooses *Each monitor in its own window* (the default) or *One window, switch monitors*: the session window then shows the monitor picked in *Show monitor* and the title names it (`- Monitor 2`). The choice is saved (`monitors_one_window`). With several guest monitors, Auto-Resize Guest does not ask for a new resolution, since a one-monitor request would switch the others off.
- **Audio (`Playback` / `Record`)**: Streams guest playback and microphone capture over WASAPI using Windows Media Foundation `MSOpusDecoder` (RFC 7845 `OpusHead`) or raw PCM fallback (toggleable in **Global Settings**).
- **Shared Folder & Smartcard**: Shares the configured local directory read-write or read-only over SPICE `spice-webdavd` HTTP/1.1 (`shared_dir`) and bridges local PC/SC smartcard readers via Windows `winscard.dll`.
- **USB Redirection & HiDPI Sync**: **Global Settings** lets you choose Host <-> Guest **HiDPI Sync** (`logical`, `guest_native`, `client_only`). **USB Devices...** lists attached USB devices via `UsbDkHelper.dll` and shows **Get UsbDk...** (the download guide: link and copy button) when `UsbDk` is not yet installed.

## Keyboard, Mouse, and Cursor

- **Keyboard**: `WM_KEYDOWN` / `WM_SYSKEYDOWN` / `WM_KEYUP` / `WM_SYSKEYUP` messages translate Windows OEM scan codes and extended flags to PC XT Set 1 make/break codes, including the `VK_NUMLOCK` non-extended exception and Korean Hangul (`0xf2`) / Hanja (`0xf1`) keys.
- **Stuck-Key Protection**: `rs_input_tracker_t` tracks every held scancode and mouse button. Switching focus away to another application (`WM_KILLFOCUS` / `WM_ACTIVATE(WA_INACTIVE)`) or pressing **Disconnect** releases all captured state automatically (clicking controls on the child toolbar keeps **Key** active).
- **Mouse & Cursor**: Client pointer coordinates map through `rs_compute_viewport_layout` / `rs_map_client_to_guest_viewport` across all 5 scaling modes in client mouse mode, or send relative `MOUSE_MOTION` deltas when **Key** capture is active. Guest cursor shapes (`ALPHA`, `MONO`, `COLOR32`, plus the 32-slot / 4 MiB cache) convert to native Win32 `HCURSOR` handles.
