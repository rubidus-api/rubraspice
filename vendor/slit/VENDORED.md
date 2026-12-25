# Vendored slit_gui_lib

A copied snapshot of `slit_gui_lib` (MIT License). Do not edit files here. If a defect is found or a feature is missing, report it upstream and resync from a released commit.

- Snapshot: `v0.0.16` (commit `19e3ca9`), taken `2026-12-25`, MIT License.
- Files taken: `src/slit_gui.h`, `src/core/` (including `win_core.{c,h}` and `mod_api.h`), `LICENSE`. Of the optional modules `src/mod/native.c` (dark mode for Win32 windows) and `src/mod/dialogs.c` (questions in place of message boxes) are taken; the core hooks of the others link zero bytes when unused.
- Scope: Minimal Win32 GDI UI library used for the connection list panel and floating top toolbar (`SLIT_GUI_PANEL`, `SLIT_GUI_CHILD`, `SLIT_GUI_TIGHT`, `slit_gui_box_rect`, `slit_gui_attach` / `slit_gui_handle_msg` / `slit_gui_detach` / `slit_gui_create`).
- Windows compile/link requirements: `-Ivendor/slit/src` and `-lgdi32 -luser32 -ladvapi32`.
