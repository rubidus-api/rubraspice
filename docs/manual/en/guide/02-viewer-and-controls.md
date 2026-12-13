# Viewer and Controls

Once authenticated, RubraSpice hides the Connections panel and opens a Per-Monitor v2 DPI-aware viewer window rendering the guest display via Win32 GDI (`StretchDIBits`).

![RubraSpice viewer rendering a remote workstation desktop beneath the compact SlitGUI top toolbar](../../../../screenshots/viewer-toolbar.png)

## Top Toolbar

An interactive `slit_gui_lib` child toolbar sits at the top edge of the viewer window:

| Control | Behaviour |
|---|---|
| **Pin Bar** | Pinned by default (`32` DIPs top inset). When unpinned, the viewer expands edge-to-edge and the compact bar floats centered only when the pointer moves to the top `12` pixels. |
| **Ctrl+Alt+Del** | Sends the atomic XT make/break sequence (`Ctrl`, `Alt`, `Delete`) to the guest without triggering the local Windows Secure Attention Sequence. |
| **Fit** | Scales the guest surface with aspect-ratio preservation (letterboxed or pillarboxed in dark charcoal); uncheck for unscaled `1:1` pixels. |
| **Capture (Ctrl+Alt+F12)** | Confines the pointer to the viewer (`ClipCursor`) and keeps `Alt+F4` forwarded to the guest rather than closing the host window. |
| **Disconnect** | Sends release-all for pressed keys/buttons, joins worker threads, closes all SPICE channels, and returns to the Connections panel. |

Beside the buttons, the status area displays the current guest surface dimensions and connection state (for example, `2560x1600 | Connected`).

## Keyboard, Mouse, and Cursor

- **Keyboard**: `WM_KEYDOWN` / `WM_SYSKEYDOWN` / `WM_KEYUP` / `WM_SYSKEYUP` messages translate Windows OEM scan codes and extended flags to PC XT Set 1 make/break codes, including the `VK_NUMLOCK` non-extended exception and Korean Hangul (`0xf2`) / Hanja (`0xf1`) keys.
- **Stuck-Key Protection**: `rs_input_tracker_t` tracks every held scancode and mouse button. Switching focus away (`WM_KILLFOCUS` or `WM_ACTIVATE(WA_INACTIVE)`) or pressing **Disconnect** releases all captured state automatically.
- **Mouse & Cursor**: Client pointer coordinates map through `rs_compute_fit_rect` / `rs_map_client_to_guest` when client (absolute) mouse mode is active, or delta `MOUSE_MOTION` in captured relative mode. Guest cursor shapes (`ALPHA`, `MONO`, `COLOR32`, plus the 32-slot / 4 MiB cache) convert to native Win32 `HCURSOR` handles with hotspot alignment.
