# Vendored slit_gui_lib

A copied snapshot of `slit_gui_lib` (MIT License). Do not edit files here. If a defect is found or a feature is missing, report it upstream and resync from a released commit.

- Snapshot: commit `cd11ed7`, taken `2026-12-13`, MIT License.
- Files taken: `src/slit_gui.h`, `src/core/`, `LICENSE`.
- Scope: Minimal Win32 GDI UI library used for the connection list panel and floating top toolbar (`slit_gui_attach` / `slit_gui_handle_msg` / `slit_gui_detach` / `slit_gui_create`).
- Windows compile/link requirements: `-Ivendor/slit/src` and `-lgdi32 -luser32 -ladvapi32`.
