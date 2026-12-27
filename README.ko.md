**한국어** | [English](README.md) — **RubraSpice v0.2.24** — [Pages](https://rubidus-api.github.io/rubraspice/) — [EXE(x64)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-0.2.24-win-x64.exe) · [CLI(x64)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-cli-0.2.24-win-x64.exe) · [Linux(x64)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-cli-0.2.24-linux-x86_64) · [PDF(en)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-manual-0.2.24-en.pdf) · [PDF(ko)](https://github.com/rubidus-api/rubraspice/releases/download/v0.2.24/rubraspice-manual-0.2.24-ko.pdf)

# RubraSpice

[`proven_c_lib`](vendor/proven/VENDORED.md), [`slit_gui_lib`](vendor/slit/VENDORED.md), 그리고 직접적인 Win32/WinAPI만으로 구현한 ISO C23 네이티브 Windows x64 SPICE 클라이언트입니다.

![RubraSpice 뷰어와 상단 플로팅 툴바](screenshots/viewer-toolbar.png)

## 배경

[`proven_c_lib`](vendor/proven/VENDORED.md), [`slit_gui_lib`](vendor/slit/VENDORED.md), 그리고 직접적인 Win32/WinAPI만으로 구현한 ISO C23 네이티브 Windows x64 SPICE 클라이언트입니다.

## 주요 특징

- **가벼운 단일 네이티브 바이너리**: GTK, GLib, GStreamer, `spice-client-glib`, 외부 DLL 의존성 없이 정적 링크된 Windows x64 단일 실행 파일(`rubraspice.exe`)로 바로 실행됩니다.
- **보안 우선 SPICE 전송**: RedLink v2.2와 1024-bit RSA-OAEP-SHA1 티켓 인증 및 SPICE `AUTH_SASL`(Windows SSPI Kerberos `GSSAPI` SSO/수동 자격 증명, RFC 4752 / RFC 4422 SSF 프레이밍, TLS 위 `PLAIN`)을 지원하며 기본값은 검증된 TLS(CA PEM 지정 지원, 평문은 체크 해제 시 명시적 허용)입니다. 실행 파일 옆 `rubraspice.ini`에는 비밀번호를 저장하지 않고, 인증 직후 `proven_mem_wipe` 및 `SecureZeroMemory`로 메모리에서 즉시 소거합니다.
- **디스플레이·코덱·오디오 파이프라인**: 동적 `d3d11.dll` / `d3dcompiler_47.dll` 기반 Direct3D 11 / DXGI 하드웨어 스왑체인 출력(`WARP` -> Win32 `GDI` 자동 폴백 및 선택적 GPU `NV12 -> BGRA` 셰이더 변환), `BITMAP`, `LZ_RGB`, `GLZ`(멀티 서피스 사전 완전 지원), `LZ4`, `QUIC` 클린룸 MIT 소프트웨어 디코더, Windows WIC JPEG/MJPEG 디코더, Media Foundation 스트림 디코딩(`H.264` / `VP8` / `VP9` / `HEVC`을 서버에 알리고 MJPEG보다 우선 요청, 서버의 GStreamer 인코더 여부를 알려 주는 `[Video]` 로그), 내장 `libopus`로 압축하는 WASAPI 기반 SPICE `Playback`/`Record` 오디오(서버에 Opus가 없으면 PCM)를 포함합니다.
- **Win32 GDI 뷰어 및 SlitGUI 인터페이스**: 전체 창 Per-Monitor DPI v2 인식 및 3모드 Host <-> Guest HiDPI 동기화(`hidpi_sync`), 멀티모니터(최대 4대), **Settings**·**Messages**가 포함된 저장 접속 목록, 마스킹 비밀번호 모달, 5가지 화면 스케일 모드(`Fit`, 스크롤 지원 `1:1`, `Stretch`, `Integer`, `Auto`), 전체 화면(`Ctrl+Alt+Enter`), 게스트 `HCURSOR` 동기화, `WH_KEYBOARD_LL` XT Set 1 입력 패스스루(**Key**, `Ctrl+Alt+F12`), 실시간 `vdagent` 클립보드(**M** 메뉴), Windows 기본 파일 열기 창 기반 업로드(**M** 메뉴) 및 드래그 앤 드롭, 게스트가 보낸 파일 수신(선택형 `off`/`ask`/`auto` 정책 + MOTW), WebDAV 공유 폴더(`spice-webdavd`, **M** 메뉴), PC/SC 스마트카드(`winscard.dll`), USB 리디렉션(`usbredir` + 선택형 `daynix/UsbDk` Apache-2.0 런타임), 실시간 대역폭·코덱 **Session Info**, 별도 `[YY-MM-DD HH:MM:SS]` **Messages & Log** 창을 제공합니다.

## 다운로드 및 사용 방법

[GitHub 릴리즈](https://github.com/rubidus-api/rubraspice/releases/latest)에서 단일 실행 파일(`rubraspice-0.2.24-win-x64.exe`)을 내려받아 압축 해제나 설치 없이 바로 실행하세요. 저장된 접속 목록과 전역 설정(`[settings]`)은 실행 파일과 같은 폴더의 `rubraspice.ini`에 저장됩니다. USB 리디렉션을 사용하려면 오픈소스 [`daynix/UsbDk`](https://github.com/daynix/UsbDk)(Apache-2.0) 드라이버가 필요하며, [`UsbDk_1.0.22_x64.msi`](https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi)를 직접 내려받아 실행하세요. **USB Devices...** 창의 **Get UsbDk...** 버튼은 설치 순서와 링크, 주소 복사 버튼을 보여 줍니다.
스크립트·자동화용 명령줄 실행기는 같은 페이지에서 따로 내려받습니다. Windows용(10 1903 이후, 11)은 `rubraspice-cli-0.2.24-win-x64.exe`, Linux용(x86-64, glibc 2.34 이상)은 `rubraspice-cli-0.2.24-linux-x86_64`입니다. 각각 실행 파일 하나이며 압축 파일에 들어 있지 않습니다. [매뉴얼 6장](docs/manual/ko/guide/06-command-line-runner.md)을 보세요. AI 앱은 MCP 서버(`--mcp`)로 쓸 수 있고, 셸을 쓰는 AI 에이전트용 [스킬 문서](docs/skills/rubraspice-cli/SKILL.md)도 있습니다.


![RubraSpice 접속 목록 창](screenshots/connections-panel.png)

1. **Connections** 창에서 SPICE 서버 정보(`Host`, `Port`, `Verify TLS`, **Browse...** 버튼으로 `CA PEM` 선택)를 입력하거나 프로필을 선택한 뒤 **Save Profile**, **Settings**, **Messages** 버튼을 사용할 수 있습니다.
2. **Connect**를 누르고 마스킹된 대화상자에 SPICE 티켓 비밀번호를 입력합니다(비밀번호가 없으면 빈 칸).
   공유기 VPN 뒤에 있는 서버라면 **Import .conf...**로 VPN 클라이언트 설정(공유기가 내주는 `.conf` 파일, [터널](docs/manual/ko/guide/03-profiles-and-security.md#wireguard-터널) 참고)을 프로필에 붙입니다. 설정은 직접 정한 암호로 암호화되어 저장되고(Argon2id + XChaCha20-Poly1305), 연결할 때마다 그 암호를 묻습니다. RubraSpice가 내장 터널로 서버에 접속하므로 VPN 어댑터나 관리자 권한이 필요 없습니다.
3. 뷰어 상단 툴바에서 **Pin**, **Fit** *(화면 모드 메뉴: 비율 맞춤, 1:1, 꽉 채움, 정수 배율, 창 크기에 맞춰 게스트 해상도 자동 조절, 고정 해상도, 창 크기 조절 시 비율 유지)*, **F**/**W** *(전체 화면 / 창 모드 전환)*, **Size** *(창을 게스트 화면에 맞춤)*, **Res.** *(Display & Resolution)*, **M** *(메뉴: Passthrough Input `Ctrl+Alt+F12`, `Ctrl+Alt+Del`, 클립보드 연동, 업로드, 공유·수신 폴더, USB, Always on Top, Session Info, Messages & Log, Settings, Guest Setup 도움말)*, **✕** *(Disconnect)*를 사용할 수 있습니다.

## 현재 지원 범위

- **지원 (`v0.2.24`)**: SPICE 티켓 비밀번호(`AUTH_SPICE`) 및 SASL(`AUTH_SASL`: SSPI Kerberos `GSSAPI` + TLS 위 `PLAIN`) 인증, 검증 TLS 및 명시적 평문 TCP, Direct3D 11 / DXGI 하드웨어 출력(`auto`/`d3d11`/`gdi`, GPU `NV12 -> BGRA`) 및 GDI 폴백, Main / Display(최대 4모니터) / Cursor / Inputs 채널, `vdagent` 클립보드·파일 전송·HiDPI/`MONITORS_CONFIG` 해상도 제어, 오디오(`Playback`/`Record`), WebDAV 공유 폴더(`spice-webdavd`), 스마트카드(PC/SC), USB 리디렉션(`UsbDkHelper.dll`), `BITMAP` / `LZ_RGB` / `LZ_PLT` / `GLZ` / `LZ4` / `QUIC` / WIC JPEG 디코딩, 실시간 대역폭/코덱 진단 및 별도 **Messages & Log** 창.
- **Virgl 3D 게스트 (포트를 연 QEMU `gl=on`, spice-server 0.16)**: 화면이 H.264, VP8, VP9 스트림으로 오며 다른 영상과 똑같이 디코딩합니다. GPU 버퍼를 흉내 낸 spice-server로 확인했고 실제 GPU로는 아직 확인하지 않았습니다.

## 구조

- **코어 (`src/core/`)**: 이식 가능한 C23 SPICE 프로토콜, RedLink/RSA-OAEP-SHA1/TLS 전송·대역폭 계측(`rs_spice_conn`), SASL/RFC 4422 SSF 엔진(`rs_sasl`), Display 상태·픽스맵 캐시(`rs_display`), Inputs·뷰포트 스케일링(`rs_inputs`), Cursor 상태(`rs_cursor`), Audio/WebDAV/Smartcard/USBRedir 코덱(`rs_audio`, `rs_opus`, `rs_webdav`, `rs_smartcard`, `rs_usbredir`), INI 프로필·전역 설정(`rs_profiles`, `rs_settings`), `vdagent` 프레이밍(`rs_vdagent`) — Linux ASan/UBSan 및 Windows 11 x64 네이티브 11개 시험군 검증.
- **소프트웨어 디코더 (`src/codec/`)**: 클린룸 BITMAP/LZ/GLZ/QUIC 디코더.
- **Windows 프론트엔드 (`src/win/`)**: Direct3D 11 / DXGI 출력(`win_d3d11.c`), Per-Monitor v2 DPI 뷰어·멀티모니터 창(`win_viewer_sub.c`), SSPI Kerberos/SASL 공급자(`win_sasl.c`), WIC/MF/D3D11 디코더(`win_codec.c`), WASAPI 오디오(`win_audio.c`), WebDAV 재일 서버(`win_webdav.c`), PC/SC 스마트카드(`win_smartcard.c`), 동적 `UsbDkHelper.dll` USB 리디렉션(`win_usbdk.c`, `win_usb_dlg.c`), 워커 엔진(`win_session.c`), **Res.** / **Settings** / **Info** / **Messages & Log** 창, 컴팩트 SlitGUI 인터페이스(`win_ui.c`).
- **기반 라이브러리 (`vendor/proven/`, `vendor/slit/`)**: `proven_c_lib` `v0.151.1` (`098d55c2`) 및 `slit_gui_lib` `v0.0.16` (`19e3ca9`).

## 빌드 및 테스트

`nob` 드라이버를 한 번 부트스트랩한 뒤 빌드와 테스트를 실행합니다:

```sh
cc nob.c -o nob
./nob test                   # Linux ASan + UBSan 코어 테스트 스위트
./nob build -target windows  # MinGW-w64로 build/windows/rubraspice.exe 교차 빌드
sh scripts/dist.sh           # dist/ 아래 단일 Windows x64 .exe 및 SHA256SUMS 생성
```

C23 컴파일러가 필요합니다(Linux `gcc`/`clang`, Windows x64 교차 빌드용 `x86_64-w64-mingw32-gcc`; `proven_c_lib`는 MSVC를 지원하지 않습니다).

## 문서

- [문서 목차](docs/manual/README.md) · [한국어 매뉴얼](docs/manual/ko/README.md) · [English Manual](docs/manual/en/README.md)
- 온라인 HTML 및 PDF: [rubidus-api.github.io/rubraspice/](https://rubidus-api.github.io/rubraspice/)

## 저작권과 라이선스

Copyright (c) 2026 rubidus <rubidus [at] gmail.com>.
MIT License — 자세한 내용은 [LICENSE](LICENSE)를 참고하세요. 서드파티 고지는 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)([`vendor/proven/THIRD_PARTY_NOTICES.md`](vendor/proven/THIRD_PARTY_NOTICES.md), [`vendor/slit/LICENSE`](vendor/slit/LICENSE))에 있습니다.
