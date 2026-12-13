**한국어** | [English](README.md) · [Pages](https://rubidus-api.github.io/rubraspice/) · [릴리즈](https://github.com/rubidus-api/rubraspice/releases/latest) · [매뉴얼](https://rubidus-api.github.io/rubraspice/ko/manual/) · [PDF](https://rubidus-api.github.io/rubraspice/download/rubraspice-manual-0.0.3-ko.pdf)

# RubraSpice

[`proven_c_lib`](vendor/proven/VENDORED.md), [`slit_gui_lib`](vendor/slit/VENDORED.md), 그리고 직접적인 Win32/WinAPI만으로 구현한 ISO C23 네이티브 Windows x64 SPICE 클라이언트입니다.

![RubraSpice 뷰어와 상단 플로팅 툴바](screenshots/viewer-toolbar.png)

## 주요 특징

- **가벼운 단일 네이티브 바이너리**: GTK, GLib, GStreamer, `spice-client-glib`, 외부 DLL 의존성 없이 정적 링크된 Windows x64 단일 실행 파일(`rubraspice.exe`)로 바로 실행됩니다.
- **보안 우선 SPICE 전송**: RedLink v2.2와 1024-bit RSA-OAEP-SHA1 티켓 인증을 지원하며 기본값은 검증된 TLS(CA PEM 지정 지원, 평문은 체크 해제 시 명시적 허용)입니다. 실행 파일 옆 `rubraspice.ini`에는 비밀번호를 저장하지 않고, 인증 직후 `proven_mem_wipe` 및 `SecureZeroMemory`로 메모리에서 즉시 소거합니다.
- **내장 이미지·스트림 디코더**: `BITMAP`, `LZ_RGB`, `GLZ`, `LZ4`, `QUIC` 클린룸 MIT 소프트웨어 디코더, Windows WIC JPEG/MJPEG 디코더, 동적 `mfplat.dll` 기반 Media Foundation(`H.264` / `VP8` / `VP9`) 훅을 포함합니다.
- **Win32 GDI 뷰어 및 SlitGUI 인터페이스**: Per-Monitor v2 DPI 인식, 저장 접속 목록 패널, 마스킹 비밀번호 모달, `StretchDIBits` 화면 맞춤(`Fit` / `1:1`), 전체 화면 모드(`Ctrl+Alt+Enter`), 게스트 `HCURSOR` 동기화, `WH_KEYBOARD_LL` XT Set 1 키 전달(`Win`·`Alt+Tab`·`Alt+F4`·한/영·한자 및 `Ctrl+Alt+End`로 `Ctrl+Alt+Del` 전송), 포커스 해제 시 키 일괄 해제, `Ctrl+Alt+F12` 캡처 전환, 단일 행 상단 툴바, `[YY-MM-DD HH:MM:SS]` 타임스탬프 멀티라인 로그 창(`Log`)을 제공합니다.

## 다운로드 및 사용 방법

[GitHub 릴리즈](https://github.com/rubidus-api/rubraspice/releases/latest)에서 단일 실행 파일(`rubraspice-0.0.3-win-x64.exe`)을 내려받아 압축 해제나 설치 없이 바로 실행하세요. 저장된 접속 목록은 실행 파일과 같은 폴더의 `rubraspice.ini`에 저장됩니다.

![RubraSpice 접속 목록 창](screenshots/connections-panel.png)

1. **Connections** 창에서 SPICE 서버 정보(`Host`, `Port`, `Verify TLS`, 선택적 `CA PEM`)를 입력하거나 저장된 프로필을 선택한 뒤 필요하면 **Save Profile**로 저장하고, **Log** 버튼으로 타임스탬프 연결/오류 로그를 확인할 수 있습니다.
2. **Connect**를 누르고 마스킹된 대화상자에 SPICE 티켓 비밀번호를 입력합니다(비밀번호가 없으면 빈 칸).
3. 뷰어 상단 SlitGUI 툴바에서 **Pin**, **Fullscreen (`Ctrl+Alt+Enter`)**, **Ctrl+Alt+Del (`Ctrl+Alt+End`)**, **Fit**, **Capture (`Ctrl+Alt+F12`)**, **Log**, **Disconnect**를 사용할 수 있습니다.

## 현재 지원 범위

- **지원**: SPICE 티켓 비밀번호 인증(`SPICE_COMMON_CAP_AUTH_SPICE`), 검증 TLS 및 명시적 평문 TCP, Main / Display / Cursor / Inputs 채널, `BITMAP` / `LZ_RGB` / `LZ_PLT` / `LZ4` / `QUIC` / WIC JPEG 디코딩, 단계별 상세 연결/프로토콜 오류 진단 및 타임스탬프 로그 창.
- **추후/미검증(`v0.0.3` 기준)**: SASL / Kerberos 인증, 게스트 에이전트(`vdagent` 클립보드·해상도·파일 전송), 오디오, USB / 스마트카드 리디렉션, 실시간 H.264/VP8/VP9 비디오 스트림 대상 Media Foundation 실행 검증.

## 구조

- **코어 (`src/core/`)**: 이식 가능한 C23 SPICE 프로토콜, RedLink/RSA-OAEP-SHA1/TLS 전송, Main/Display/Cursor/Inputs 상태, 검사 산술 기반 서피스 검증(`rs_surface_validate`), XT 스캔코드·트래커, INI 프로필(`rs_profiles`) — Linux ASan/UBSan에서 단위·라이브 테스트 수행.
- **소프트웨어 디코더 (`src/codec/`)**: 클린룸 BITMAP/LZ/GLZ/QUIC 디코더 및 코덱 라우팅(`rs_codec.h`).
- **Windows 프론트엔드 (`src/win/`)**: DPI 인식 Win32 GDI 뷰어, WIC/MF 디코더(`win_codec.c`), 채널별 스레드 세션 엔진(`win_session.c`), SlitGUI 접속 목록 및 상단 툴바(`win_ui.c`).
- **기반 라이브러리 (`vendor/proven/`, `vendor/slit/`)**: `proven_c_lib` `v0.136.0` 및 `slit_gui_lib` `v0.0.3` (`cbc1838`).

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

## 라이선스

MIT License — 자세한 내용은 [LICENSE](LICENSE)를 참고하세요. 서드파티 고지는 [`vendor/proven/THIRD_PARTY_NOTICES.md`](vendor/proven/THIRD_PARTY_NOTICES.md) 및 [`vendor/slit/LICENSE`](vendor/slit/LICENSE)에 있습니다.
