# Third-Party Notices

RubraSpice itself is licensed under the [MIT License](LICENSE). It statically builds against the vendored MIT libraries below and optionally interacts at runtime with OS/user-installed components noted here.

## Vendored Libraries (Included in Source & Binaries)

- **`proven_c_lib`** (`v0.139.0`, commit `998fd19a`, [vendor/proven/](vendor/proven/VENDORED.md))
  - License: MIT (`vendor/proven/LICENSE`)
  - Upstream notices (including `nob.h` MIT/Unlicense and RFC 7932 Brotli dictionary BGP-78 notice): [`vendor/proven/THIRD_PARTY_NOTICES.md`](vendor/proven/THIRD_PARTY_NOTICES.md)

- **`slit_gui_lib`** (`v0.0.10`, commit `7f08620`, [vendor/slit/](vendor/slit/VENDORED.md))
  - License: MIT ([`vendor/slit/LICENSE`](vendor/slit/LICENSE))

## Build-Time Tooling (Not Distributed in `rubraspice.exe`)

- **`nob.h`** (`vendor/proven/nob.h`)
  - Dual-licensed MIT / The Unlicense (Copyright (c) 2024 Alexey Kutepov); compiled solely into the local `nob` build helper.

## Optional Runtime Components (Not Bundled or Statically Linked)

- **`daynix/UsbDk`** (<https://github.com/daynix/UsbDk>)
  - License: Apache License 2.0
  - Relationship: RubraSpice neither bundles nor redistributes `UsbDk` or `UsbDkHelper.dll`. USB redirection optionally loads an already-installed `UsbDkHelper.dll` at runtime (`LOAD_LIBRARY_SEARCH_SYSTEM32` or `%ProgramFiles%\UsbDk Runtime Library\`) and provides an optional **Install UsbDk...** button opening a visible user-confirmed `winget` console.

- **Windows Standard System Components**:
  - Dynamically loaded optional OS APIs: `d3d11.dll` / `d3dcompiler_47.dll` (Direct3D 11 / DXGI presentation & GPU NV12 conversion), `secur32.dll` (SSPI Kerberos `GSSAPI` authentication), `mfplat.dll` (Media Foundation H.264/VP8/VP9 & `MSOpusDecoder`), and `winscard.dll` (PC/SC Smartcard), all loaded strictly via `LOAD_LIBRARY_SEARCH_SYSTEM32`.
  - Standard Windows import libraries only (`ADVAPI32`, `bcrypt`, `COMCTL32`, `comdlg32`, `CRYPT32`, `GDI32`, `KERNEL32`, `msvcrt`, `ole32`, `SHELL32`, `USER32`, `WS2_32`).
