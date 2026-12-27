# 구조와 빌드

RubraSpice는 플랫폼 비의존 C23 프로토콜 로직과 Win32 플랫폼 코드를 분리하여, 코어 전체를 Linux ASan+UBSan 환경과 MinGW-w64 Windows x64 환경 모두에서 빌드하고 시험합니다.

## 디렉터리 구성

| 경로 | 역할 |
|---|---|
| `src/core/` | 이식 가능한 ISO C23 SPICE 코어: RedLink, RSA-OAEP-SHA1, TLS/TCP 프레이밍·대역폭 계측(`rs_spice_conn`), SASL/RFC 4422 SSF(`rs_sasl`), Display 상태·픽스맵 캐시(`rs_display`), Inputs·뷰포트 스케일링(`rs_inputs`), Cursor 상태(`rs_cursor`), Audio/WebDAV/Smartcard/USBRedir 코덱(`rs_audio`, `rs_opus`, `rs_webdav`, `rs_smartcard`, `rs_usbredir`), INI 프로필·전역 설정(`rs_profiles`, `rs_settings`), `vdagent` 프레이밍(`rs_vdagent`), 동영상 스트림 코덱 협상(`rs_video`). `<windows.h>` 미포함. |
| `src/codec/` | 클린룸 MIT 소프트웨어 디코더(`rs_img_bitmap.c`, `rs_img_lz.c`, `rs_img_quic.c`). |
| `src/win/` | 직접 Win32/WinAPI Per-Monitor v2 프론트엔드: Direct3D 11 / DXGI 스왑체인 출력(`win_d3d11.c`), 동적 SSPI Kerberos(`win_sasl.c`), WIC/MF·GPU NV12 디코더(`win_codec.c`), WASAPI 오디오(`win_audio.c`), 보조 모니터 뷰어(`win_viewer_sub.c`), WebDAV 재일(`win_webdav.c`), PC/SC 스마트카드(`win_smartcard.c`), 동적 `UsbDkHelper.dll` 로더·선택기(`win_usbdk.c`, `win_usb_dlg.c`), 워커 엔진(`win_session.c`), **Messages & Log**(`win_log.c`), **Session Info**(`win_info.c`), **Guest Setup** 도움말(`win_guest_help.c`, 본문 `win_guest_help_text.c`), **Res.**·**Settings**(`win_res_dlg.c`, `win_settings_dlg.c`), SlitGUI UI(`win_ui.c`), DPI 진입점(`win_main.c`). |
| `vendor/proven/` | 벤더링된 `proven_c_lib` `v0.151.1` (`098d55c2`, MIT): 검사 산술, 명시적 할당자, 길이 기반 문자열(RFC-0077), 분리된 `io`/`fmt`/`float` 모듈(RFC-0076), deflate, 암호, 소켓, TLS. |
| `vendor/slit/` | 벤더링된 `slit_gui_lib` `v0.0.16` (`19e3ca9`, MIT): 가벼운 텍스트 스팬 기반 Win32 GDI UI 라이브러리 (`SLIT_GUI_PANEL`, `SLIT_GUI_CHILD`, `SLIT_GUI_TIGHT`, 런타임 테마 API). |
| `vendor/opus/` | 소리를 압축하고 푸는 `libopus` 1.6.1의 필요한 부분(BSD-3-Clause)입니다. |
| `tests/` | Linux ASan+UBSan 11개 단위·적대적 시험군(`test_core`, `test_p1..p4`, `test_audio`, `test_multimon`, `test_webdav_scard`, `test_usbredir`, `test_sasl`, `test_security`) 및 선택적 라이브 SPICE 시험. |

## 채널별 스레드 모델

`proven_tls_transport` 상태를 여러 스레드에서 동시에 읽고 쓰지 않도록, `win_session.c`는 연결된 SPICE 채널(`Main`, `Display`, `Cursor`, `Inputs`)마다 전담 워커 스레드를 하나씩 둡니다:

```c
// Inputs 스레드가 inp_ch를 단독 소유하고, UI 스레드는 input_lock 아래 명령만 큐에 넣습니다.
rs_win_input_cmd_t cmd = { .kind = RS_INP_CMD_KEY_DOWN, .u1 = scancode };
rs_win_session_enqueue_input(sess, &cmd);
```

## 소스에서 빌드하기

모든 대상은 `nob.c`를 통해 `-std=c23 -Wall -Wextra -Werror`로 경고 없이 빌드됩니다:

```sh
cc nob.c -o nob
./nob test                   # Linux ASan+UBSan 코어·코덱·입력·커서·TLS 시험
./nob build -target windows  # x86_64-w64-mingw32-gcc로 Windows x64 빌드
./nob test -target windows   # build/windows/rubraspice-tests.exe 생성
sh scripts/dist.sh           # dist/rubraspice-<ver>-win-x64.exe 단일 파일 및 SHA256SUMS 생성
```

C23 컴파일러가 필요합니다(Linux는 `gcc` 또는 `clang`, Windows 교차 빌드는 `x86_64-w64-mingw32-gcc`; `proven_c_lib`는 MSVC를 지원하지 않습니다).

## 제3자 소프트웨어

실행 파일에는 다음 라이선스의 `libopus`가 들어 있습니다.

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
