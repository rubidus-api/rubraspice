# Third-Party Notices

RubraSpice itself is licensed under the [MIT License](LICENSE). It statically builds against the vendored libraries below (MIT, and BSD-3-Clause for `libopus`) and optionally interacts at runtime with OS/user-installed components noted here.

## Vendored Libraries (Included in Source & Binaries)

- **`proven_c_lib`** (`v0.151.1`, commit `098d55c2`, [vendor/proven/](vendor/proven/VENDORED.md))
  - License: MIT (`vendor/proven/LICENSE`)
  - Upstream notices (including `nob.h` MIT/Unlicense and RFC 7932 Brotli dictionary BGP-78 notice): [`vendor/proven/THIRD_PARTY_NOTICES.md`](vendor/proven/THIRD_PARTY_NOTICES.md)

- **`slit_gui_lib`** (`v0.0.16`, commit `19e3ca9`, [vendor/slit/](vendor/slit/VENDORED.md))
  - License: MIT ([`vendor/slit/LICENSE`](vendor/slit/LICENSE))

- **`libopus`** (1.6.1, the encoder and decoder only, [vendor/opus/](vendor/opus/VENDORED.md))
  - License: BSD-3-Clause ([`vendor/opus/COPYING`](vendor/opus/COPYING)), which also names the royalty-free patent licenses:

```text
Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic,
                    Jean-Marc Valin, Timothy B. Terriberry,
                    CSIRO, Gregory Maxwell, Mark Borgerding,
                    Erik de Castro Lopo, Mozilla, Amazon

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of Internet Society, IETF or IETF Trust, nor the
names of specific contributors, may be used to endorse or promote
products derived from this software without specific prior written
permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

Opus is subject to the royalty-free patent licenses which are
specified at:

Xiph.Org Foundation:
https://datatracker.ietf.org/ipr/1524/

Microsoft Corporation:
https://datatracker.ietf.org/ipr/1914/

Broadcom Corporation:
https://datatracker.ietf.org/ipr/1526/
```

## Build-Time Tooling (Not Distributed in `rubraspice.exe`)

- **`nob.h`** (`vendor/proven/nob.h`)
  - Dual-licensed MIT / The Unlicense (Copyright (c) 2024 Alexey Kutepov); compiled solely into the local `nob` build helper.

## Optional Runtime Components (Not Bundled or Statically Linked)

- **`daynix/UsbDk`** (<https://github.com/daynix/UsbDk>)
  - License: Apache License 2.0
  - Relationship: RubraSpice neither bundles nor redistributes `UsbDk` or `UsbDkHelper.dll`. USB redirection optionally loads an already-installed `UsbDkHelper.dll` at runtime (`LOAD_LIBRARY_SEARCH_SYSTEM32` or `%ProgramFiles%\UsbDk Runtime Library\`) and provides an optional **Install UsbDk...** button opening a visible user-confirmed `winget` console.

- **Windows Standard System Components**:
  - Dynamically loaded optional OS APIs: `d3d11.dll` / `d3dcompiler_47.dll` (Direct3D 11 / DXGI presentation & GPU NV12 conversion), `secur32.dll` (SSPI Kerberos `GSSAPI` authentication), `mfplat.dll` (Media Foundation H.264/VP8/VP9), and `winscard.dll` (PC/SC Smartcard), all loaded strictly via `LOAD_LIBRARY_SEARCH_SYSTEM32`.
  - Standard Windows import libraries only (`ADVAPI32`, `bcrypt`, `COMCTL32`, `comdlg32`, `CRYPT32`, `GDI32`, `KERNEL32`, `msvcrt`, `ole32`, `SHELL32`, `USER32`, `WS2_32`).
