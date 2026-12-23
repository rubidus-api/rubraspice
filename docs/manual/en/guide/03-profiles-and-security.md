# Profiles and Security

RubraSpice enforces strict separation between durable connection configuration and volatile credentials.

## Saved Profile Format

Connection profiles are stored in `rubraspice.ini` in the same folder as the running executable:

```ini
[office-vm]
host=spice.example.internal
port=5900
tls=1
ca_path=C:\certs\spice-ca.pem
```

- Up to `32` profiles are supported (`RS_MAX_PROFILES`).
- **Duplicate** copies the selected saved connection into a new draft named `<name> (copy)` (then `(copy 2)` and so on): host, port, TLS, CA file and the encrypted tunnel settings, as saved. Change the name if you like and click **Save Profile**; nothing is written before that.
- Profile names reject control characters, `[`, `]`, and `=`; hosts reject whitespace and control bytes; ports require `1..65535`.
- **Editing the `.ini` by hand**: a save changes only what you changed in the app. Every other line stays as you wrote it: comments, blank lines, spacing, order, line endings, keys this version does not know, and lines it cannot read. A changed value is written into its own line; a new key goes after the last key of its section; a new profile goes at the end of the file; deleting a profile removes its section; moving one with **▲** or **▼** moves its whole section, with the comment lines right above it.
- A hand-edited `password=` line (or `passwd`, `pass`, `pwd`, `ticket`, `secret`, `token`) is ignored: RubraSpice never reads a password from the file and never writes one. Like any line it does not own, the line stays as you wrote it, so remove it yourself if you do not want it there.
- **Moving the `.ini` between versions**: a profile section this version cannot read (written by a newer RubraSpice, or damaged) stays as it is and is shown grey in Saved Connections, where its ✕ removes it; a new profile cannot take its name. If the file cannot be read at all (larger than 1 MiB, unreadable, not text), RubraSpice says so at start and saves nothing until the file is fixed or moved away.
- If a save fails (for example the file is read-only), RubraSpice says so in a message box.
- No password or SPICE ticket is ever accepted on the command line.

## Transport & Surface Guardrails

- **Verified TLS by Default**: When `tls=1`, RubraSpice validates the peer certificate chain against the supplied CA PEM and checks the server hostname (`PROVEN_ERR_UNTRUSTED` and `PROVEN_ERR_NAME_MISMATCH` fail closed with no plaintext fallback).
- **Plaintext Opt-In**: Plaintext TCP is only attempted when **Verify TLS** is explicitly unchecked in the profile.
- **Bounds Before Allocation**: All RedLink replies, SPICE messages (`max_msg_bytes`), surface dimensions (`rs_surface_validate` with `PROVEN_CKD_*` checked arithmetic), and cursor dimensions (`1..256`) are validated before heap allocation or surface copy.

## WireGuard Tunnel

A profile can reach its SPICE server through RubraSpice's own WireGuard client, for example the VMs behind a home router's WireGuard. Only that profile's SPICE connections go through the tunnel: RubraSpice installs no network adapter or route, opens no listening port and needs no administrator rights, and other programs on the PC cannot use the tunnel.

1. Ask the router (or other WireGuard server) for a client configuration: a `.conf` file in the usual `wg-quick` format, with one `[Peer]`.
2. In **Connections**, select or create the profile, click **Import .conf...** on the **Tunnel** row and pick the file. RubraSpice checks the file, then asks for a password twice: the settings are stored encrypted with it. The row then shows the peer, the tunnel address and whether a preshared key is set; keys are never shown. Later the row only says `password-protected`: the details stay encrypted until you connect.
3. Set **Host** to the SPICE server's IPv4 address inside the tunnel, or to its name, then **Save Profile**. The address must be covered by the `.conf`'s `AllowedIPs`. A name is asked only of the `.conf`'s `DNS =` servers, inside the tunnel (over TCP, port 53), never of the PC's own resolver; give the full name (`vm1.example.lan`), as search domains in `DNS =` are not used. **Verify TLS** checks the certificate against what you typed as **Host**.
4. **Connect**: the **SPICE Authentication** dialog also asks for the **Tunnel password**. RubraSpice opens the settings with it, completes the WireGuard handshake (up to 15 s), then opens the SPICE channels through it. **Verify TLS** still applies inside the tunnel.

- **Storage**: the `.conf` is stored only encrypted with your password (`wg_conf_sealed=` in `rubraspice.ini`), so the `.ini` can be copied to another PC or Windows user and used there with the same password. The value names its algorithms, for example `$rswg1$argon2id$v=19,m=65536,t=10,p=1$xchacha20-poly1305$...`: the key is derived from the password with Argon2id (64 MiB, 10 passes) and the settings are encrypted with XChaCha20-Poly1305. A later version can add algorithms and still read this form; a value written by a newer version with an algorithm this one does not know is refused with its name.
- **Password**: asked at every connect and never saved; it is wiped as soon as the settings are open. A password is required (1 to 256 bytes); there is no minimum length, but anyone who gets the `.ini` can try passwords offline, so use a long one. To change it, select the profile, click **Change password...** on the Tunnel row, type the current password and the new one twice, then **Save Profile** (copies of the `.ini` elsewhere keep the old password). A forgotten password cannot be recovered: import the `.conf` again.
- **Host-side keys**: keys that configure a host (`PostUp`, `ListenPort`, `Table`, ...) are dropped and never run; IPv6 entries are skipped.
- **No direct fallback**: if the password is wrong (`Wrong tunnel password (or damaged settings)`), **Host** is not inside `AllowedIPs`, or the handshake gets no answer, the profile does not connect at all.
- **Keepalive**: while connected, RubraSpice sends a small keepalive every 25 s (or every `PersistentKeepalive` seconds if the `.conf` sets it), so the server can still reach it through NAT after a quiet spell.
- **Security**: the router is authenticated by its public key from the `.conf` (WireGuard's Noise handshake); someone in between can block the connection but not read or change it. **Remove tunnel** (then **Save Profile**) deletes the encrypted settings.
- **Log and Session Info**: `[Tunnel]` lines record the handshake (round trip), session renewals every two minutes, and failures; the Session Info **Tunnel** line shows the tunnel address, handshakes, packets and dropped packets. Neither shows keys or the endpoint.
- **Trademark**: "WireGuard" and the "WireGuard" logo are registered trademarks of Jason A. Donenfeld. RubraSpice's tunnel is an independent implementation of the protocol, written from the published protocol description; it is not made by, endorsed by, or affiliated with the WireGuard project ([wireguard.com](https://www.wireguard.com/)).

## Current Scope and Limitations

- **Authentication**: Supports RedLink v2.2 with SPICE ticket password (`RSA-OAEP-SHA1`) and `AUTH_SASL` (dynamic `secur32.dll` Windows SSPI Kerberos `GSSAPI` for `spice/<host>` SPN with RFC 4752 security-layer wrap and RFC 4422 SSF transport framing, plus RFC 4616 `PLAIN` over verified TLS).
- **Channels & Agent**: Implements Main, Display (up to 4 monitors), Cursor, Inputs, SPICE `vdagent` (clipboard UTF-8 sync, file upload/download with selectable `off`/`ask`/`auto` download policy and MOTW tagging, HiDPI sync, and `MONITORS_CONFIG`), Audio (`Playback` / `Record`), Shared Folder WebDAV (`spice-webdavd`), Smartcard (`winscard.dll`), and USB redirection (`usbredir` 1.x + dynamic `UsbDkHelper.dll`).
- **Execution & Path Jails**: WebDAV file operations canonicalize relative paths, reject symlink/reparse traversal (`FILE_FLAG_OPEN_REPARSE_POINT`), and stay confined inside the configured `shared_dir`. `d3d11.dll`, `d3dcompiler_47.dll`, `secur32.dll`, `mfplat.dll`, `winscard.dll`, and `UsbDkHelper.dll` are loaded dynamically only via `LOAD_LIBRARY_SEARCH_SYSTEM32` (or explicit `%ProgramFiles%\UsbDk Runtime Library\`), preserving the exact 12 standard Windows OS import DLLs, and `daynix/UsbDk` (Apache-2.0) is never installed silently without user confirmation.
- **Codecs**: `BITMAP`, `LZ_RGB`, `GLZ`, `LZ4`, and `QUIC` software paths, Windows WIC JPEG decoding, and Windows 11 `MSOpusDecoder` audio MFT are verified; Media Foundation (`H.264`/`VP8`/`VP9`) video decoding compiles and links cleanly against `mfplat.dll` / `mfuuid` but awaits live video-stream server coverage.
