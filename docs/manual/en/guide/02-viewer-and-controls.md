# Viewer and Controls

Once authenticated, RubraSpice hides the Connections panel and opens a Per-Monitor v2 DPI-aware viewer window rendering the guest display via Win32 GDI (`StretchDIBits`).

![RubraSpice viewer rendering a remote workstation desktop beneath the compact SlitGUI top toolbar](../../../../screenshots/viewer-toolbar.png)

## Top Toolbar

An interactive `slit_gui_lib` child toolbar sits at the top edge of the viewer window:

| Control | Behaviour |
|---|---|
| **Pin** | Pinned by default (`38` DIPs top inset). When unpinned, the viewer expands edge-to-edge and the compact bar floats centered when the pointer moves to the top `6` pixels. |
| **Fullscreen** | Toggle borderless full-monitor fullscreen mode (`Ctrl+Alt+Enter`). Moving the pointer to the top edge reveals the floating bar. |
| **Ctrl+Alt+Del** | Sends the atomic XT make/break sequence (`Ctrl`, `Alt`, `Delete`) to the guest without triggering the host Windows SAS. Shortcut: `Ctrl+Alt+End` or `Ctrl+Alt+Insert`. |
| **Fit** | Scales the guest surface with aspect-ratio preservation (letterboxed or pillarboxed in dark charcoal); uncheck for unscaled `1:1` pixels. |
| **Capture** | Confines the pointer (`ClipCursor`) and installs a foreground `WH_KEYBOARD_LL` hook (`Ctrl+Alt+F12` toggles; active automatically in Fullscreen) to forward `Win`, `Alt+Tab`, `Alt+Esc`, `Alt+F4`, and other system keys to the guest. |
| **Log** | Opens the resizable timestamped Log viewer (`[YY-MM-DD HH:MM:SS]`) backed by a read-only multiline `EDIT` control with **Copy All** and **Clear**. |
| **Disconnect** | Sends release-all for pressed keys/buttons, joins worker threads, closes all SPICE channels, and returns to the Connections panel. |

Beside the buttons, the status area displays the current guest surface dimensions and connection state (for example, `2560x1600 | Connected`).

## Keyboard, Mouse, and Cursor

- **Keyboard**: `WM_KEYDOWN` / `WM_SYSKEYDOWN` / `WM_KEYUP` / `WM_SYSKEYUP` messages translate Windows OEM scan codes and extended flags to PC XT Set 1 make/break codes, including the `VK_NUMLOCK` non-extended exception and Korean Hangul (`0xf2`) / Hanja (`0xf1`) keys.
- **Stuck-Key Protection**: `rs_input_tracker_t` tracks every held scancode and mouse button. Switching focus away (`WM_KILLFOCUS` or `WM_ACTIVATE(WA_INACTIVE)`) or pressing **Disconnect** releases all captured state automatically.
- **Mouse & Cursor**: Client pointer coordinates map through `rs_compute_fit_rect` / `rs_map_client_to_guest` when client (absolute) mouse mode is active, or delta `MOUSE_MOTION` in captured relative mode. Guest cursor shapes (`ALPHA`, `MONO`, `COLOR32`, plus the 32-slot / 4 MiB cache) convert to native Win32 `HCURSOR` handles with hotspot alignment.
