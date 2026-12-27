# Changelog

All notable changes to this project will be documented in this file.

This project follows Keep a Changelog.

## [Unreleased]

## [0.2.24] - 2026-12-27

### Added

- The Opus sound codec is built in (libopus 1.6.1). Playback and the microphone are now compressed on every Windows, about 0.1 instead of 1.5 Mbit/s each way, whether or not Windows has an Opus codec of its own. The program grows by about 0.33 MB.
- `rubraspice-cli --audio opus` receives the sound compressed, for slow lines; the default stays exact samples. `audio-stat` also reports `codec` and `bytes`.

### Changed

- The microphone sends Opus in packets of 10 ms. The Windows codec was fed 20 ms, which spice-server refuses.

### Fixed

- Colours of H.264, VP8, VP9 and HEVC video above 576 lines were slightly off (green too bright, red too dark): they were read as BT.601 where the server sends BT.709. This concerns the Windows viewer and `rubraspice-cli` on both systems. MJPEG was right.

## [0.2.23] - 2026-12-27

### Added

- `rubraspice-cli --mcp`: AI apps that support the Model Context Protocol can use a VM through the runner, over standard input and output and without an open port. The user names the server when registering it; files are off unless a folder is given with `--files`.
- A skill document for AI agents that use `rubraspice-cli` (`docs/skills/rubraspice-cli/SKILL.md`).

### Changed

- `proven_c_lib` re-vendored: `v0.151.1` (`098d55c2`), from `v0.150.0`.

### Fixed

- Windows `rubraspice-cli --stdin`: when the input was a socket or a Wine pipe, the runner did not notice its end and kept a processor busy.

## [0.2.22] - 2026-12-26

### Security

- Shared folder: the rest of a refused or failed upload is thrown away. It was read as new requests before, so that a file with the text of a `DELETE` request could delete a file in a share with write access. This also holds when more connections come at once than the client takes.
- The memory a server can make the client use for screen surfaces has a total limit, not only one per surface.
- Clipboard text received from the guest is wiped from memory after use. Release builds have stack protection and checked string functions.

### Fixed

- Closing the session window while a toolbar menu or one of its dialogs was open could crash.
- Keys and mouse buttons no longer stay pressed in the guest after leaving an extra monitor window, after releasing a button outside the window, or when the connection was too slow to take them.
- The mouse wheel is no longer far too fast on precision touchpads.
- Sound comes back when the output device goes away or changes during a session.
- Shared folder: a file that cannot be read no longer cuts the whole share off; a folder that cannot be listed in full gives an error, not a part of it; too long names, wrong ranges and a full disk are answered as they should be.
- A copied text over 2 MiB no longer leaves the text before it to be pasted in the guest.
- A failed save while deleting a connection is said, and the connection stays.
- `rubraspice-cli`: a script that cannot be read (a folder, no memory, too large) is an error; it ended with 0 without running a line. Scripts from a pipe work. One unreadable connection in `rubraspice.ini` no longer makes the others unusable.

## [0.2.21] - 2026-12-25

### Added

- When the server keeps sending a video that Windows cannot decode (H.264 or VP9 in 4:4:4 color, with no other codec allowed), a note over the picture says why it stands still and which host setting helps. It comes once per connection; a click hides it.
- TLS connections use the hybrid key exchange X25519MLKEM768 where the server has it (OpenSSL 3.5 or newer), so that traffic recorded now stays closed to a later quantum computer. Other servers connect as before.

### Changed

- Questions, warnings and the UsbDk guide have the app's own look and follow the Windows light or dark setting. A failed save while RubraSpice is in the background still shows a Windows message box, to be on top of everything.
- `slit_gui_lib` re-vendored: `v0.0.16` (`19e3ca9`), from `v0.0.15`. The chosen tab and hovered buttons are readable in high contrast.
- `proven_c_lib` re-vendored: `v0.150.0` (`4e12f79a`), from `v0.141.0`.

## [0.2.20] - 2026-12-25

### Added

- Dark mode for the rest of the app: the password, Res., USB, log, info and Guest Setup Help windows, the title bar of the session window and the toolbar handle follow the Windows setting, also while open. Menus and message boxes stay light.

### Changed

- `slit_gui_lib` re-vendored: `v0.0.15` (`f38aa2f`), from `v0.0.14`.
- When the guest removes its screen during a session (often its display went to sleep), the window says so and how to wake it, instead of only "Connected".
- Guest Setup Help: why H.264 or VP9 frames may not decode on Windows (the server encodes 4:4:4 color) and the host setting that fixes it.

## [0.2.19] - 2026-12-25

### Added

- `rubraspice-cli`: `record-start` and `record-stop` record the guest's screen, or a region of it, with its sound as an MP4 file while other commands run. Linux needs the `ffmpeg` program; Windows needs nothing more.

## [0.2.18] - 2026-12-24

### Fixed

- Connecting while a video was playing in the guest could crash the SPICE server, and the VM with it. The video codec preference is now sent only after the server has set the display up (Windows and `rubraspice-cli`).

## [0.2.17] - 2026-12-23

### Added

- `rubraspice-cli` for Windows: the same commands as on Linux, as its own download (`rubraspice-cli-<version>-win-x64.exe`). JPEG and video are decoded with what Windows has.
- WireGuard profiles: **Host** can be a name. It is asked only of the `.conf`'s DNS servers, inside the tunnel.

## [0.2.16] - 2026-12-23

### Added

- `rubraspice-cli`: `connect ws://...` and `wss://...` reach a SPICE server behind a WebSocket (`websockify`, web consoles) without a local bridge. `wss` checks the certificate.
- `rubraspice-cli`: `--password-file` and `--password-fd`, so the password need not be in the environment.
- `rubraspice-cli`: `clip-set` and `clip-get` (any Unicode text, so also Korean input by pasting), `upload`, `status`, and `audio-stat` and `audio-wav` for the guest's sound.

### Changed

- `rubraspice-cli`: a session that went down can be left with `disconnect` or replaced with `connect`; before, both were refused. Direct connections use TCP keepalive, WebSocket ones pings.
- `slit_gui_lib` re-vendored: `v0.0.14` (`5aa53bc`), from `v0.0.12`. In Connections and Settings, a click on another control while a text field is open now acts on that control at once.
- Manual: the PDF covers show the icon.
- Windows: sound waits 60 ms before it starts and keeps what a stalled network delivers late (up to 0.4 s) instead of dropping it, so an unsteady connection is heard as one gap instead of several. If that leaves sound needlessly late for 10 seconds, one short stretch is skipped.
- Windows: relative mouse moves waiting to be sent are added together, and direct connections use TCP keepalive (after 60 s of silence).
- Windows: the log says which video codecs the server names and whether it takes a codec preference and stream reports.

### Fixed

- A change of mouse mode during a session was ignored: `MAIN_MOUSE_MODE` is 4 bytes, not 8. When the server falls back to relative mode, the client now sees it and asks for absolute mode again, with the 2-byte request the protocol defines (Windows and `rubraspice-cli`).
- A mouse pointer in constant use could disappear from the client's cache after 128 other pointers, and then failed to show ("cursor cache miss"). The cache now drops the least recently used pointer, like the server, and holds 512.

## [0.2.15] - 2026-12-23

### Added

- Connections: ▲ and ▼ on each saved connection move it up or down; the new order is saved at once. In `rubraspice.ini` whole sections trade places, with their comments; nothing else in the file changes.

### Changed

- Windows: video is no longer held back by the monitor's refresh. Receiving and decoding go on while the window waits to show a picture; 1080p MJPEG on a 32 Hz display went from about 33 to 70 frames per second received.
- Windows: the client tells the server how video frames arrive (`STREAM_REPORT`), so a server that supports it can fit quality and rate to the connection.
- Video frames are copied to the screen buffer in rows instead of pixel by pixel, bottom-up streams no longer need a separate flip, and one frame buffer is reused instead of a new one per frame.

### Fixed

- Security: a server could make the client read freed memory by sending a drawing whose mask or source is a cached image together with a second image that replaces it in the cache.
- A Display channel accepts 64 video streams instead of 32. spice-server opens up to 50; video in the extra ones stayed frozen.
- `rubraspice-cli`: the FFmpeg decoders refuse frames far larger than any allowed screen before allocating memory for them.

## [0.2.14] - 2026-12-22

### Fixed

- GLZ `LZ_TYPE_RGBA (9)` trailing alpha streams now use GLZ match decoding (`pixel_flag`, `image_flag`, `image_dist`, `long_pix`, `len += 2`, 1-byte literals) instead of plain LZ `ONE_BYTE`, preserving RGB bytes and leaving cross-image alpha values untouched (plain `LZ_RGB` RGBA keeps plain LZ decoding).
- GLZ matches with `pixel_flag == 1 && long_pix == 1` now read `image_dist` (`image_flag` bytes) before the `pixel_ofs[17..24]` byte, matching live `libspice-server` wire order.
- GLZ dictionary eviction now runs before inserting the newly decoded image so obsolete images do not consume budget or slots prematurely.
- Palette-less 1-bit `LZ_PLT` (`PLT1_BE` / `PLT1_LE`, `num_pal == 0`) now falls back to `bit ? 0xffffffff : 0xff000000` to match `BITMAP` decoding.
- Windows primary and extra Display channels now advertise an 8 Mi-pixel GLZ dictionary window (instead of `0`, which had silently disabled GLZ and Auto GLZ), backed by a 48 MiB (1.5× headroom) O(1) hash-indexed dictionary supporting up to 16,384 entries; `rubraspice-cli` shares the same constants.

## [0.2.13] - 2026-12-20

### Fixed

- In fullscreen mode with client (absolute) mouse mode, the host pointer is no longer confined to the viewer monitor and can move freely across all four edges (top, bottom, left, right) to adjacent monitors while keyboard passthrough stays active. Pointer confinement now applies only in server (relative) mouse mode while captured, active, and not minimized; `MAIN_MOUSE_MODE` updates request client mode once when newly advertised and update confinement immediately.

## [0.2.12] - 2026-12-19

### Added

- `rubraspice-cli` for Linux x86-64, a separate download (`rubraspice-cli-0.2.12-linux-x86_64`): runs a script of commands against one SPICE server with no window: connect, keys, text, mouse, waits on the screen (`wait-display`, `wait-change`, `wait-still`, `wait-pixel`), region screenshots as PNG, guest resolution. Prints one JSON line per command. Reads commands one at a time with `--stdin`. The password comes from `--password-env NAME` or the terminal, never from an argument. Manual chapter 6. It is its own bare executable, never inside an installer or archive (D20); the Windows build comes later.
- Linux: JPEG images and video streams (MJPEG, H.264, VP8, VP9, HEVC) are decoded with the system's FFmpeg 7, opened at run time (D19). Nothing of FFmpeg is linked or shipped. The decoded pixels equal the `ffmpeg` binary's own decode.
- **Res.** → *Monitor windows*: guest monitors can be shown each in its own window (as before) or in one window that switches between them (*Show monitor*). The choice is saved as `monitors_one_window`.

### Fixed

- Drawings and video limited to part of the screen (a clip) were read wrong: SPICE sends the clip rectangles inline, but they were read as an offset. These drawings were dropped or drawn from shifted data (odd, flipped-looking account icons on the Windows sign-in screen), and every video clip update failed (`DISPLAY_STREAM_CLIP ... the value does not fit` in the log).
- Video streams the server marks as bottom-up are now turned the right way up, as spice-gtk does. Before, parts of a playing video could show upside down.
- With several guest monitors, Auto-Resize Guest no longer sends a one-monitor resolution request that would switch the other guest monitors off.

## [0.2.11] - 2026-12-19

### Changed

- New screenshots in the README, the manual (web and PDF) and the homepage: the current Connections window with **Duplicate**, the sign-in dialog, and a live session window. The viewer screenshot of 0.2.10 was taken down because the test Windows was not activated yet. The program is the same as 0.2.10.

## [0.2.10] - 2026-12-19

### Added

- **M** menu: **Redraw Guest Screen** makes the guest redraw its whole screen (it sets the guest resolution 8 pixels narrower for a moment and back), for a Windows guest that comes back from display sleep black or in pieces. Needs the guest agent and one guest monitor.
- Connections: **Duplicate** copies the selected saved connection into a new draft named `<name> (copy)`; change the name and Save Profile.

### Fixed

- The session window could stay black, mostly after connecting or after the monitor went to sleep. A picture that was not shown (monitor off, screen locked or covered) is now presented again once it would be shown. A repaint Windows asks for, the monitor waking, the PC resuming and a display change all present the picture again. A lost graphics device is recreated instead of switching to the slower GDI renderer for the rest of the session. These cases are now logged in Messages (`[Renderer]`, `[Display]`).
- When the guest turns its display off (power saving), the window says so and how to wake it instead of staying black. During a mode change it shows "changing" instead of giving up the GPU renderer.
- A Windows guest with a QXL display could come back from display sleep as a black screen that filled in only piece by piece where the mouse moved: the guest makes its screen again and redraws only what changes. RubraSpice now keeps the last picture when the guest makes its screen again at the same size, and a new screen that stays undrawn shows a message instead of black (`[Display]` lines in Messages).

## [0.2.9] - 2026-12-18

### Changed

- **Saving `rubraspice.ini` changes only what you changed.** Comments, blank lines, spacing, order, line endings, unknown keys and lines this version cannot read (a hand-typed `password=` line too, which is still ignored) stay exactly as they are; a changed value is written into its own line, a new profile goes at the end, a deleted profile takes its section with it. Before, a save wrote the file anew and dropped comments.

### Fixed

- **A failed save is shown.** When `rubraspice.ini` cannot be written (for example it is read-only), a message box says so; before, only the log did.

## [0.2.8] - 2026-12-18

### Fixed

- **`rubraspice.ini` keeps what this version cannot read.** One line this version did not accept (for example a tunnel value written by a newer RubraSpice) made it start with no profiles, and the next save erased them all. Now the readable profiles load, a profile it cannot read is kept as it is and shown grey in Saved Connections (its ✕ removes it), unknown keys are written back, and a file that cannot be read at all is never overwritten: RubraSpice says so at start. A `password=` line typed into the file is still never written back.
- The connection error shown in the session window said "See the Messages _Log window": the `&` was drawn as an underline prefix.

## [0.2.7] - 2026-12-18

### Fixed

- **Old button names in messages and help**: the log hints for a missing sound device or shared-folder port pointed to the removed `?` button; they now say *M > Help: Guest Setup*. Guest Setup Help, its status line and the clipboard tooltip named **Clip.**, **Up**, **Share** and "turn Fit on"; they now name the **M** menu items and **Fit** → *Guest Resolution Follows the Window*. The manual and README say the same.
- **The Hangul key (한/영) and the Hanja key reach the guest.** They were sent as the one-byte codes F2/F1, which a SPICE server reads as key releases, so the guest never saw them; on a Korean keyboard layout this also took right Alt (which Windows turns into the Hangul key) and right Ctrl. They are now sent as right Alt and right Ctrl, which a Korean Windows guest turns back into Hangul and Hanja.
- **The host's input method stays out of the session window.** A Korean input method on the host (for example RubraKey or the Microsoft IME) took the Hangul key and right Alt to switch the host's own input mode when input was not captured; the session window no longer has an input method, so these keys go to the guest.

### Changed

- **Tunnel wording and trademark notice**: the README describes the tunnel as a VPN tunnel that imports the router's `.conf`; the manual's tunnel section carries the WireGuard trademark notice and says RubraSpice's tunnel is an independent implementation, not affiliated with the WireGuard project.

## [0.2.6] - 2026-12-18

### Added

- **Size** on the session toolbar sizes the window to the guest screen: its own size when it fits on the monitor, otherwise as large as fits with the same aspect ratio.
- **Fit is a screen-mode menu**: fit, 1:1 pixels, stretch, integer zoom, the guest resolution following the window, a fixed guest resolution, and **Keep Aspect Ratio When Resizing the Window** (dragging a window edge keeps the guest's shape; saved in `rubraspice.ini`).
- **M menu** on the session toolbar: Passthrough Input (Key), Ctrl+Alt+Del, clipboard sync, upload, shared and received folders, cancel transfer, USB devices, **Always on Top**, Session Info, Messages & Log, Global Settings and Guest Setup help, grouped; it holds every command of the title bar's window menu.
- **✕ on each saved connection** deletes that profile after asking.
- **UsbDk download guide**: **Get UsbDk...** in USB Devices and **UsbDk (this PC)...** in Guest Setup Help show the steps, a link to `UsbDk_1.0.22_x64.msi` (the newest release) and the release page, and a button that copies the address.

### Changed

- **Shorter toolbar**: Key, Clip., Up, Share, Log and ? moved into the M menu (? is now *Help: Guest Setup...*); the bar is Pin, Fit, F/W, Size, Res., M, ✕.
- **Connections window**: Profile Details on top, the Saved Connections list below it; the window is taller for more saved connections (up to ten rows, then it scrolls).
- **No more winget**: the UsbDk button no longer opens a `winget` terminal (winget is missing on many systems); you download and run the installer yourself, and RubraSpice never downloads or runs it.
- **Window titles use an ASCII hyphen**: `RubraSpice 0.2.6 - Connections`, `RubraSpice - <profile>`.

## [0.2.5] - 2026-12-18

### Added

- **Change the tunnel password**: **Change password...** on the Tunnel row asks the current password and the new one twice and encrypts the WireGuard settings again (fresh salt and nonce, current cost); a wrong current password changes nothing.

### Changed

- **One way to open the unpinned toolbar**: with the toolbar handle on (the default), the top-edge mouse hover no longer opens the toolbar; turning the handle off in **Global Settings** brings the hover back.
- **Disconnect is an ✕ button** with a "Disconnect" tooltip.
- **Homepage download button**: the main button on the project homepage (English and Korean) downloads `rubraspice-<version>-win-x64.exe` directly; an *All releases* link keeps the release list.

## [0.2.4] - 2026-12-18

### Added

- **Built-in WireGuard tunnel (per profile)**: **Import .conf...** in the Connections window attaches a WireGuard client `.conf` to a profile; RubraSpice then reaches that SPICE server through its own WireGuard connection, without a network adapter, routes or admin rights, and without opening the LAN to other programs. The `.conf` is stored encrypted with a password asked at import (twice) and at every connect (a **Tunnel password** field in **SPICE Authentication**), so `rubraspice.ini` works on another PC; the stored value names its algorithms (Argon2id, XChaCha20-Poly1305) so later versions can add others; the password is never saved and keys are never logged. The profile's Host must be an IPv4 address inside the `.conf`'s `AllowedIPs`; a tunnelled profile never falls back to a direct connection. Session Info shows a `Tunnel:` line (address, handshakes, round trip, drops). Checked against WireGuard for Windows and a router's WireGuard.
- **Toolbar handle**: when the session toolbar is not pinned, a small translucent box sits on an edge of the viewer. Tap it for the toolbar on that edge (a row on the top or bottom, one column on the left or right); drag it anywhere and it snaps to the nearest edge, remembered in `rubraspice.ini`. A finger could not reach the 6 px hover band; it can reach this, also in Fullscreen. **Global Settings** → *Toolbar handle* turns it off.

### Changed

- **Version in the window titles**: the Connections window (`RubraSpice 0.2.x — Connections`) and the Guest Setup Help window show the version; the help window's status box starts with it, so **Copy** carries it into a report.
- **Slimmer, touch-friendly session toolbar**: the pinned top row and the hover bar are 28 px instead of 34 px at 100 % scale (no empty strip above or below the buttons), while the buttons are taller (about 22 px instead of 18) and the one- and two-letter ones (`F`, `Up`, `?`) are wider, for a finger.
- **Compact Connections and Global Settings layout**: the Connections buttons sit side by side and **Port** / **Browse...** follow their fields directly (no tab-stop gaps). **Global Settings** is rebuilt on `slit_gui_lib` like the Connections window, grouped under headings with each label and its choice on one line, and stays inside the screen.
- **`slit_gui_lib` re-vendored**: `v0.0.12` (`09542ea`), from `v0.0.10`.
- **`proven_c_lib` re-vendored**: `v0.141.0` (`fbaf4dfb`), from `v0.137.0`: adds BLAKE2s, HMAC/HKDF-BLAKE2s and XChaCha20-Poly1305 (for the WireGuard tunnel), Argon2id and BLAKE2b (for the password-encrypted WireGuard settings) and the new `fs/` library that `io/` now uses.
- **Connections screenshot**: `screenshots/connections-panel.png` re-captured with the compact layout and the **Tunnel** row.

### Deprecated

### Removed

### Fixed

- **Esc deleted the selected profile**: in the Connections window, `Esc` pressed the **Delete** button (it was marked as the cancel button), removing the profile without a question. **Delete** is no longer bound to `Esc` and now asks before deleting.

### Security

## [0.2.3] - 2026-12-16

### Fixed

- **Viewer freeze / no picture**: The picture could stay at "Connected" from the start, or stop updating later, while sound, clicks and the session kept working and nothing was logged (D3D11 and GDI alike). The frame-ready notice was re-armed only by a successful paint, so one skipped paint (for example while the guest surface was being recreated on a resolution change, or with an extra monitor window closed) stopped all later repaints. The UI now re-arms it as soon as it receives the notice.
- **vdagent reconnect**: Main-channel message numbers for `NAME`, `UUID` and `AGENT_CONNECTED_TOKENS` were off by two (115/116/117 instead of upstream 113/114/115), so when the guest agent restarted (guest logon/logoff, session switch, agent update) its reconnect notice was misread and clipboard, file transfer and resolution sync stayed off until reconnecting. Numbers now match spice-protocol, pinned by a test.

### Changed

- **Viewer screenshot**: `screenshots/viewer-toolbar.png` re-captured on Windows 11 with the 11-control toolbar.
- **Missing sound / shared-folder devices are named**: RubraSpice no longer links Playback, Record or WebDAV when the server's channel list lacks them; it logs "The VM has no SPICE sound device" (or sound input / webdav port) instead of a bare `server closed connection` EOF, and the **?** checklist says the same.
- **Guest Setup window reorganized**: a topic list (Overview, Downloads, Windows guest, Linux guest, Shared folder, Sound, Video streaming, Host, Messages & Log) with clickable, copyable links, including direct download links for virtio-win, SPICE guest tools, vdagent, QXL, spice-webdavd and UsbDk. Manual chapter 5 gains the same downloads, Windows and Linux guest setup, and codec negotiation.

### Added

- **Guest and Host Setup chapter and help**: the **?** window and a new manual chapter now cover the host side: adding a SPICE sound device (`ich9-intel-hda` + `hda-duplex` at a fixed PCI address) and the `org.spice-space.webdav.0` port on TrueNAS SCALE 25.10 (`command_line_args`) or plain libvirt, how to undo it, and what each log line means.
- **H.264 / VP8 / VP9 / HEVC video streams**: RubraSpice now announces every stream codec this PC can decode (Media Foundation decoders found at connect, MJPEG always) and asks the server for H.264 > VP9 > VP8 > HEVC > MJPEG. Before, it announced none, so servers sent MJPEG only. Decoders run in low-latency mode; a codec that keeps failing is dropped and the next one asked for. Verified on Windows 11 with real H.264, VP8, VP9 and HEVC frames.
- **Video log and server GStreamer check**: `[Video]` log lines show this PC's decoders, the preference sent, each stream's codec and size, the decoder used, and whether the server has GStreamer encoders (a non-MJPEG stream) or likely not (MJPEG although H.264 was preferred). Session Info and the Guest Setup status show the same.

## [0.2.2] - 2026-12-16

### Added

- **Viewer toolbar**: **F**/**W** button toggles fullscreen (label follows the current mode), **Log** button opens the **Messages & Log** window, and **?** opens **Guest Setup**.
- **Guest Setup window** (`win_guest_help.c`): live status of guest `vdagent`, WebDAV shared folder, audio playback and microphone, with install steps for `virtio-win` guest tools, `spice-webdavd` and the Intel HDA sound device, and buttons that open the download pages.
- **Share button**: Replaces **Dn**. Opens the WebDAV shared folder in Explorer, offers to open **Settings** when sharing is off, and shows Off / Waiting / Read-only / Read/Write status in its tooltip. The received-files folder moved to **Res.** → **Received Files** and the window menu (*Open Received Files Folder*) and now opens directly in Explorer. While connected, **Share** opens the folder the WebDAV channel was opened with and flags Settings that need a reconnect.

### Changed

- **Shared folder (WebDAV)**: The WebDAV worker now serves exactly the folder and read-only flag captured when the channel connected, instead of re-reading Settings that may have changed in between.
- **Drag-and-drop upload**: Dropped folders and unreadable files are reported, and each drop shows the result in **Messages & Log** instead of failing silently.

## [0.2.1] - 2026-12-15

### Security

- **SPICE `AUTH_SASL` & SSPI Kerberos (`rs_sasl`, `win_sasl`, `rs_spice_link`)**: Required server mutual-authentication final tokens before accepting completion, enforced negotiated RFC 4752 QOP/maxbuf and RFC 4422 SSF transport wrapping, prevented authentication downgrade, fixed an SSPI `empty_w` stack use-after-free, wiped plaintext SASL tail buffers, and bounded SASL step and frame allocations.
- **Shared Folder WebDAV (`rs_webdav`, `win_webdav`)**: Rejected HTTP request smuggling (`Content-Length` / `Transfer-Encoding` ambiguity, malformed headers, embedded NUL bytes), prevented temp-file truncation and TOCTOU races, blocked Windows DOS device names with extensions (such as `CON.txt`), and added streaming `PUT` support for payloads above 16 KiB instead of rejecting with `431`.
- **USB Redirection (`win_usbdk`)**: Hardened dynamic `UsbDkHelper.dll` loading, UsbDk device enumeration/handle lifetimes, and `UsbdStatus` error propagation.
- **Transport, Wire & Config Hygiene**: Enforced per-channel RX payload caps, UTF-8 and control-character sanitization in `rubraspice.ini` loading (`rs_settings`, `rs_profiles`), and fail-closed checked wire readers/writers (`rs_wire.h`).

### Fixed

- **Display & Image/Video Codecs (`rs_display*`, `rs_img_*`, `win_codec.c`, `win_d3d11.c`)**:
  - Fixed `SpiceBitmap` inline pixel reading (resolving `DRAW_COPY` `INVALID_FORMAT` errors on live QEMU/SPICE servers), `DrawAlphaBlend` `flags8` offset and double-premultiply, `DRAW_OPAQUE` / self-surface copy overlap, and `STREAM_CREATE` 6-byte wire offset alignment (enabling H.264/MJPEG streams).
  - Fixed `LZ4`, `JPEG_ALPHA`, `QUIC`, and `GLZ` wire parsing and alpha handling, `IMF2DBuffer` stride bounds checks, Media Foundation sample leaks, D3D11 `RowPitch` texture uploads, and non-fatal recovery for unknown/oversized display operations with raised cache and resource limits.
- **Main, VDAgent, Inputs & Cursor (`rs_vdagent`, `rs_inputs`, `rs_cursor`, `win_vdagent`, `win_clipboard`, `win_xfer`, `win_viewer_input`)**:
  - Removed the erroneous 8-byte `VDIChunkHeader` on Main-channel `AGENT_DATA` (resolving `[vdagent] Disconnected` and `Stream parse reset`), fixed Inputs `flags32` multi-monitor pointer encoding, relative mouse stalls, 2 MiB CRLF clipboard expansion stalls, file-transfer `task_id` collisions and `GKeyFile` unescaping, `COLOR32` cursor alpha, Hangul/Hanja key double-toggles, and common `RS_SPICE_MSG_LIST` dispatch across channels.
- **Audio, Smartcard & USBRedir (`win_audio`, `rs_smartcard`, `win_smartcard`, `rs_usbredir`, `win_usbdk`)**:
  - Fixed `VSC_ATR` packet storms, `usbredir` capability and 64-byte header framing mismatches, Opus MFT multi-packet decoding and resampler handling, and session worker, `usb_slot_count`, and lock-order concurrency races.

### Changed

- Decomposed `src/win/win_session.c` into 5 focused Win32 session modules (`win_session.c`, `win_sess_display.c`, `win_sess_audio.c`, `win_sess_usb.c`, `win_sess_aux.c`) sharing `win_session_internal.h`.
- Introduced shared checked wire-cursor primitives in `src/core/rs_wire.h` and expanded adversarial protocol, codec, and redirection unit tests across all 11 test groups under Linux ASan+UBSan.

## [0.2.0] - 2026-12-15

### Added

- **Direct3D 11 / DXGI Hardware Presentation (`win_d3d11`, `win_viewer`, `win_viewer_sub`, `win_codec`)**:
  - Dynamically loads `d3d11.dll` and `d3dcompiler_47.dll` via `LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)` with local COM IIDs so `rubraspice.exe` keeps its exact 12 standard OS link-time DLLs.
  - Adds `FLIP_DISCARD` -> `DISCARD` swapchain presenter with automatic `Hardware` -> `WARP` -> Win32 `GDI` fallback, borderless `HTTRANSPARENT` child canvas for the primary viewer (`RubraSpiceCanvas`), direct D3D11 multi-monitor viewers, and `rs_compute_uv_rect`.
  - Adds optional hardware-only GPU pixel-shader `NV12 -> BGRA` conversion in `win_codec.c` (CPU `rs_nv12_to_bgrx` fallback) and `renderer=auto|d3d11|gdi` selection in `rubraspice.ini` / **Global Settings** + **Session Info**.
- **SPICE SASL / Kerberos Authentication (`rs_sasl`, `win_sasl`, `rs_spice_link`, `win_pw_dlg`)**:
  - Adds portable SPICE RedLink `AUTH_SASL` handshake (`RS_SPICE_COMMON_CAP_AUTH_SASL`, trailing-NUL `+ 1` wire framing), built-in RFC 4616 `PLAIN` provider (TLS-gated by default, embedded NUL check), RFC 4752 GSSAPI security-layer selection, and RFC 4422 section 3.7 4-byte BE SSF transport wrapper (`proven_transport_t`).
  - Adds dynamic `secur32.dll` (`LOAD_LIBRARY_SEARCH_SYSTEM32`) Windows SSPI Kerberos (`GSSAPI`, `spice/<host>` SPN) provider supporting Windows SSO tickets and explicit credentials (`SEC_WINNT_AUTH_IDENTITY_W`), plus `PLAIN`-over-TLS fallback.
  - Expands the **SPICE Authentication** modal with optional **Username**, **Password**, and **Prefer SASL / Kerberos (SSO)** controls, reports active auth mechanism & SSF in **Session Info**, and adds `tests/test_sasl.{h,c}` (`T016`, 11 test groups total).
- **Extended P5 Soak & Notices**:
  - Adds 250x multi-channel lifecycle soak (`tests/test_p4.c`), monotonic `--live-soak [sec]` + disconnect/reconnect soak (`tests/test_p3.c`), and `THIRD_PARTY_NOTICES.md`.
- **UI Screenshots & Docs Sync**: Refreshed `screenshots/{connections-panel,password-modal,viewer-toolbar}.png` from Windows 11 x64 and synchronized EN/KO manuals and Pages sources.

### Security & Fixed

- Hardened `win_usbdk.c` DLL loading strictly to `LOAD_LIBRARY_SEARCH_SYSTEM32` and explicit `%ProgramFiles%\UsbDk Runtime Library\UsbDkHelper.dll`.
- Fixed Win32 modal `WM_DESTROY` bug in `win_pw_dlg.c`, `win_res_dlg.c`, and `win_settings_dlg.c` where `DestroyWindow` after `rs_win_modal_run` exit overwrote `accepted = false`.

## [0.1.0] - 2026-12-14

### Added

- SPICE Audio (`Playback` channel 5 and `Record` channel 6) in `rs_audio` and `win_audio`: WASAPI playback/capture with dynamic Media Foundation `MSOpusDecoder` MFT (19-byte RFC 7845 `OpusHead` `MF_MT_USER_DATA`) and raw PCM fallback.
- Multi-Monitor support (up to 4 displays) across `rs_vdagent`, `rs_display`, `win_gdi.c`, `win_res_dlg.c`, and secondary viewer windows (`win_viewer_sub.c`) with unified input/focus routing and `MONITORS_CONFIG` layout negotiation.
- Shared Folder WebDAV channel (`spice-webdavd` channel 11, `rs_webdav` / `win_webdav`): HTTP/1.1 Class 1/2 mux server enforcing path-traversal and reparse-point filesystem jails (`FILE_FLAG_OPEN_REPARSE_POINT`).
- Smartcard PC/SC bridge (`Smartcard` channel 8, `rs_smartcard` / `win_smartcard`) via dynamically loaded `winscard.dll` (`LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)`).
- USB Redirection (`USBREDIR` channel 9, `rs_usbredir`, `win_usbdk`, `win_usb_dlg`): `usbredir` 1.x wire codec, retryable dynamic `UsbDkHelper.dll` loader (`daynix/UsbDk`, Apache-2.0, 0 extra link-time DLLs), and USB device picker dialog with a user-confirmed console helper (`cmd.exe /k winget install -e --id daynix.UsbDk`).
- Per-Monitor DPI v2 support across the viewer and all dialogs (`WM_DPICHANGED`) plus 3-mode Host <-> Guest HiDPI sync (`hidpi_sync`: `logical`, `guest_native`, `client_only`).
- Full GLZ compression decoding and `DISPLAY_MSG_LIST` batching (RFC-0002 Phases R2–R4), plus Linux ASan+UBSan suites `test_audio`, `test_multimon`, `test_webdav_scard`, and `test_usbredir` (10 test groups total).

### Changed

- Re-vendored `proven_c_lib` to `v0.137.0` (`854be2fb`) adopting RFC-0076 split modules (`io/`, `fmt/`, `float/`) and RFC-0077 counted strings without implicit NUL termination.
- Re-vendored `slit_gui_lib` to `v0.0.10` (`7f08620`) with default in-place editing, `SLIT_GUI_TIGHT` / `slit_gui_box_rect`, native 1-row wheel scrolling, and runtime theme API.
- Decomposed core, codec, and Win32 UI/session modules (RFC-0002 R3–R4) while keeping `rubraspice.exe` statically linked against only standard Windows OS DLLs.

### Security & Fixed

- Applied constant-time RSA-OAEP padding verification (`rs_rsa_oaep.c`), stricter QUIC/GLZ/Media Foundation stride bounds checks (`rs_codec`, `win_codec.c`), and fail-closed WebDAV/file-transfer jail guards.

## [0.0.5] - 2026-12-14

### Added

- Selectable 3-mode guest-to-host download policy (`download_policy=off|ask|auto`, defaulting to `ask` per-file confirmation dialog) in `rs_settings`, Global Settings UI (`win_settings_dlg.c`), and Viewer (`WM_APP_XFER_ASK` / `rs_win_session_{peek,respond}_download_prompt`).
- Shared Win32 modal dialog loop runner (`src/win/win_modal.{h,c}`) with `WM_QUIT` re-propagation and `WM_DESTROY`/`WM_NCDESTROY` handling across password, resolution, and settings modals.
- Adversarial security & memory-safety regression suite (`tests/test_security.{h,c}`, integrated into `tests/test_core.c` under ASan+UBSan).

### Security

- Replaced `ShellExecuteW(..., L"open", ...)` on untrusted guest-downloaded files (`Dn` button) with safe Explorer folder reveal (`SHOpenFolderAndSelectItems` / `explore`) and added `OFN_NODEREFERENCELINKS`; attached `Zone.Identifier` (`ZoneId=3`) Mark-of-the-Web and atomic `CREATE_NEW | FILE_FLAG_OPEN_REPARSE_POINT` creation on saved downloads.
- Hardened DLL search order via `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)` and `LoadLibraryExW(L"mfplat.dll", ..., LOAD_LIBRARY_SEARCH_SYSTEM32)`.
- Hardened `rs_vdagent_sanitize_filename` (rejecting Windows DOS reserved device names `CON`/`PRN`/`AUX`/`NUL`/`COM0-9`/`LPT0-9`, stripping Unicode Bidi overrides, preserving valid UTF-8 codepoint boundaries) and fixed `rs_vdagent_parse_file_xfer_start` duplicate invalid `name=` bypass.
- Wiped `proven_sha1_t` stack state in `rs_mgf1_sha1` (`rs_rsa_oaep.c`) and temporary clipboard conversion buffers; fixed `GlobalLock` failure publishing uninitialized `HGLOBAL` (`win_log.c`) and `CF_UNICODETEXT` OOB reads (`win_ui.c`).
- Replaced relative CWD fallbacks for `rubraspice.ini` and `downloads` with `%LOCALAPPDATA%\RubraSpice\` fallback (fail-closed if unavailable).

### Fixed

- Fixed signed `int32_t` overflow/OOB in `rs_handle_copy_bits` (+ `base.clip`), `rs_blit_clipped`, and `rs_handle_draw_fill` (`rs_display.c`), `STREAM_CREATE` 8-byte over-read (`< 56u`), QUIC cross-scanline `rle_remain` OOB read (`rs_img_quic.c`), odd-width NV12 over-read (`win_codec.c`), and uninitialized heap blit on `MF_E_TRANSFORM_NEED_MORE_INPUT` (`PROVEN_ERR_AGAIN`).
- Fixed TLS transport/session-key leak on early connect arg validation failure, removed `memset` over `_Atomic` channel counters, initialized all fields in `rs_spice_channel_handshake_transport`, and returned `PROVEN_ERR_OUT_OF_BOUNDS` in `rs_spice_parse_channels_list` when `n > cap`.
- Fixed viewer modal UAF (`modal_depth` / `close_pending`), `win_log.c` `CRITICAL_SECTION` UAF and data race (`SRWLOCK` + atomic state), VDAgent `tx_q` partial-chunk framing corruption & disconnect purge, blocking file I/O under `agent_lock`, upload `ReadFile` queue wedge, and `rs_win_session_stop` / worker error teardown races.

## [0.0.4] - 2026-12-14

### Added

- SPICE `vdagent` protocol engine (`src/core/rs_vdagent.{h,c}`, `src/core/rs_spice_proto.h`): chunking/reassembly (`VDIChunkHeader` / `VDAgentMessage`), token-paced TX/RX flow control, bidirectional / one-way UTF-8 clipboard sync with guest line-ending conversion (`LF` / `CRLF`), file upload/download with traversal sanitization & cancellation, and forced guest resolution (`VD_AGENT_MONITORS_CONFIG`).
- Global Settings (`src/core/rs_settings.{h,c}`, `src/win/win_settings_dlg.{h,c}`) persisted in the `[settings]` section of beside-executable `rubraspice.ini`, alongside saved profiles (`rs_config_parse` / `rs_config_format`).
- Display Scaling Modes (`src/core/rs_inputs.{h,c}` `rs_compute_viewport_layout` / `rs_map_client_to_guest_viewport`): aspect-preserving `Fit`, `1:1` Pixel with Win32 scrollbars, `Stretch`, `Integer` (`1x/2x/3x` with `COLORONCOLOR`), and `Auto-Resize Guest`.
- Resolution & Display modal dialog (`Res.`, `src/win/win_res_dlg.{h,c}`) providing scaling mode selection, resolution presets + custom `WxH` enforcement, fullscreen toggle, and quick access to `Ctrl+Alt+Del`, `Session Info`, `Messages`, and `Settings` (also exposed in the Viewer system menu).
- Live Session Info window (`src/win/win_info.{h,c}`) and portable bandwidth meter (`rs_bw_meter_t` + `<stdatomic.h>` channel RX/TX byte counters in `src/core/rs_spice_conn.{h,c}`) displaying real-time RX/TX rates, cumulative bytes, per-channel breakdown, codec/draw/cache/surface counts, mouse mode, `vdagent` status, and active file transfer progress.
- Native Windows `GetOpenFileNameW` dialogs for **Up** (file upload, plus `WM_DROPFILES` drag-and-drop), **Dn** (downloaded files browser), and **Browse...** (`CA PEM` picker in Connections panel).
- Multi-line English tooltips over **Key** (*Passthrough Input (Ctrl+Alt+F12)*) and **Clip.** (*Clipboard Sync (vdagent)* live status).
- P4/P5 test suite (`tests/test_p4.{h,c}`) including INI settings round-trip, all 5 scaling modes, `vdagent` codecs/chunking/sanitization, bandwidth meter, and P5 100x connect/disconnect soak under ASan+UBSan.

### Changed

- Streamlined the viewer top toolbar to 8 compact controls with zero inline status text: 4 checkboxes (**Pin**, **Fit**, **Key**, **Clip.**) and 4 buttons (**Disconnect**, **Res.**, **Up**, **Dn**), with font-measured tab-aligned widths for even ~4 px inter-control gaps and row-by-row mouse-wheel scrolling when wrapped.
- Separated diagnostic output into the dedicated **Messages & Log** window (`src/win/win_log.c`, `log_auto_open_on_error = true` by default) and moved guest resolution display to the viewer window titlebar.

### Fixed

- Fixed child-toolbar `WM_KILLFOCUS` handling in `src/win/win_ui.c` so clicking toolbar controls (`Pin`, `Fit`, `Key`, `Clip.`, `Res.`) no longer drops active Passthrough Input capture.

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
