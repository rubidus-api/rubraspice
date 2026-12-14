# Getting Started

RubraSpice is a standalone, statically linked Windows x64 SPICE client written in ISO C23 on top of `proven_c_lib`, `slit_gui_lib`, and direct Win32/WinAPI. It requires no GTK, GLib, GStreamer, or `spice-client-glib` runtime.

## Requirements

- **OS**: Windows 10 or Windows 11 (x64), Per-Monitor DPI v2 aware across all windows and dialogs.
- **Network**: Reachable QEMU/KVM SPICE endpoint configured with either verified TLS or SPICE ticket authentication (`SPICE_COMMON_CAP_AUTH_SPICE`).
- **USB Redirection (optional)**: Requires [`daynix/UsbDk`](https://github.com/daynix/UsbDk) (Apache-2.0) installed on the Windows host. The **USB Devices...** picker includes an **Install UsbDk...** helper button that opens a visible `cmd.exe` terminal with `winget install -e --id daynix.UsbDk` for your confirmation.
- **Download**: Download the standalone Windows x64 executable (`rubraspice-0.1.0-win-x64.exe`) from the GitHub Releases page and run it directly — no archive extraction, installer, or separate DLLs are needed.

## Connections Panel

When launched, RubraSpice opens the **RubraSpice — Connections** window built with `slit_gui_lib`:

![RubraSpice Connections panel showing saved profiles and editor dock](../../../../screenshots/connections-panel.png)

1. Click **New** (or select an existing profile row) to edit connection fields at the bottom edit dock:
   - **Name**: Friendly label stored as the INI section header in `rubraspice.ini`.
   - **Host**: Hostname or IPv4/IPv6 address of the SPICE server.
   - **Port**: SPICE TCP or TLS port (`1..65535`, default `5900`).
   - **CA PEM**: Optional path to the server CA PEM file used when **Verify TLS** is enabled.
   - **Verify TLS**: Checked by default. RubraSpice refuses implicit plaintext connections; uncheck this box explicitly only for trusted plaintext LAN endpoints.
2. Click **Save Profile** to persist the profile to `rubraspice.ini` next to the executable. Passwords are never saved to disk.
3. Click **Connect** to open the masked password prompt.

## Password Authentication

- Type the SPICE ticket password into the masked **SPICE Authentication** dialog (or leave blank if the server does not require a password) and press **Enter** (`Connect`).
- RubraSpice connects the Main, Display, Cursor, and Inputs channels using 1024-bit RSA-OAEP-SHA1 ticket encryption, then immediately scrubs both the temporary UTF-16 and UTF-8 password buffers from memory with `SecureZeroMemory` and `proven_mem_wipe`.

![Masked SPICE password dialog over the Connections window](../../../../screenshots/password-modal.png)
