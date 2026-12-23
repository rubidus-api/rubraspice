# Getting Started

RubraSpice is a standalone, statically linked Windows x64 SPICE client written in ISO C23 on top of `proven_c_lib`, `slit_gui_lib`, and direct Win32/WinAPI. It requires no GTK, GLib, GStreamer, or `spice-client-glib` runtime.

## Requirements

- **OS**: Windows 10 or Windows 11 (x64), Per-Monitor DPI v2 aware across all windows and dialogs.
- **Network**: Reachable QEMU/KVM SPICE endpoint configured with verified TLS, SPICE ticket authentication (`AUTH_SPICE`), or SASL (`AUTH_SASL`: Kerberos `GSSAPI` / `PLAIN`).
- **USB Redirection (optional)**: Requires [`daynix/UsbDk`](https://github.com/daynix/UsbDk) (Apache-2.0) installed on the Windows host. Download the newest installer, [`UsbDk_1.0.22_x64.msi`](https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi) (other builds and newer releases: [release page](https://github.com/daynix/UsbDk/releases/latest)), run it and accept the administrator prompt. **Get UsbDk...** in **USB Devices...** and **UsbDk (this PC)...** in **Guest Setup Help** show these steps with a link that opens your browser and a button that copies the address; RubraSpice itself never downloads or runs the installer.
- **Download**: Download the standalone Windows x64 executable (`rubraspice-0.2.17-win-x64.exe`) from the GitHub Releases page and run it directly — no archive extraction, installer, or separate DLLs are needed.

## Connections Panel

When launched, RubraSpice opens the **RubraSpice - Connections** window built with `slit_gui_lib`:

![RubraSpice Connections panel showing saved profiles and editor dock](../../../../screenshots/connections-panel.png)

1. Click **New** (or select a row of **Saved Connections**, the list below) to edit the connection fields under **Profile Details** at the top:
   - **Name**: Friendly label stored as the INI section header in `rubraspice.ini`.
   - **Host**: Hostname or IPv4/IPv6 address of the SPICE server.
   - **Port**: SPICE TCP or TLS port (`1..65535`, default `5900`).
   - **CA PEM**: Optional path to the server CA PEM file used when **Verify TLS** is enabled.
   - **Verify TLS**: Checked by default. RubraSpice refuses implicit plaintext connections; uncheck this box explicitly only for trusted plaintext LAN endpoints.
   - **Tunnel**: Optional. **Import .conf...** connects this profile through RubraSpice's own WireGuard client (see Profiles and Security, WireGuard Tunnel).
2. Click **Save Profile** to persist the profile to `rubraspice.ini` next to the executable. Passwords are never saved to disk.
3. Click **Connect** to open the **SPICE Authentication** credential & SASL prompt.

**Duplicate** copies the selected profile into a new draft named `<name> (copy)`; rename it and **Save Profile**. **Delete**, or the **✕** at the end of a list row, asks before removing that profile. **▲** and **▼** on a list row move that connection up or down; the new order is saved at once. **Settings** opens **Global Settings** (defaults for new profiles, display, clipboard and files, shared folder, devices, log). In both windows, a click outside a field being edited first confirms the text, so click a button again after typing; `Esc` cancels the edit, and a second `Esc` closes the window.

## Credential & SASL Authentication

- Leave **Username** blank for standard SPICE ticket password auth (`RSA-OAEP-SHA1`), or leave both **Username** and **Password** blank and check **Prefer SASL / Kerberos (SSO)** to use your current Windows Kerberos ticket (`spice/<host>`).
- For explicit SASL credentials (`Kerberos` `GSSAPI` or `PLAIN`-over-TLS), enter **Username** (`user@REALM`, `DOMAIN\user`, or plain user) and **Password**, then press **Enter** (`Connect`).
- RubraSpice clears the modal edit controls and immediately scrubs all temporary UTF-16/UTF-8 credential buffers from memory with `SecureZeroMemory` and `proven_mem_wipe`.

![SPICE Authentication modal over the Connections window](../../../../screenshots/password-modal.png)
