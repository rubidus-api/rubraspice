# 시작하기

RubraSpice는 `proven_c_lib`, `slit_gui_lib`, 직접적인 Win32/WinAPI만을 사용해 ISO C23으로 작성된 정적 링크 Windows x64 SPICE 클라이언트입니다. GTK, GLib, GStreamer 또는 `spice-client-glib` 런타임이 필요하지 않습니다.

## 요구 사항

- **운영체제**: Windows 10 또는 Windows 11 (x64), 모든 창과 대화상자에서 Per-Monitor DPI v2 지원.
- **네트워크**: 검증된 TLS 또는 SPICE 티켓 인증(`SPICE_COMMON_CAP_AUTH_SPICE`)으로 설정된 QEMU/KVM SPICE 서버.
- **USB 리디렉션(선택)**: Windows 호스트에 오픈소스 [`daynix/UsbDk`](https://github.com/daynix/UsbDk)(Apache-2.0) 드라이버 설치가 필요합니다. **USB Devices...** 창의 **Install UsbDk...** 버튼을 누르면 사용자 확인용 `cmd.exe` 터미널에서 `winget install -e --id daynix.UsbDk`를 실행할 수 있습니다.
- **다운로드**: GitHub 릴리즈 페이지에서 단일 Windows x64 실행 파일(`rubraspice-0.1.0-win-x64.exe`)을 내려받아 바로 실행하세요. 압축 해제, 별도 설치 프로그램, 외부 DLL이 모두 필요 없습니다.

## 접속 목록 창

프로그램을 실행하면 `slit_gui_lib`로 만든 **RubraSpice — Connections** 창이 열립니다:

![저장된 프로필 목록과 편집 영역을 보여 주는 RubraSpice 접속 목록 창](../../../../screenshots/connections-panel.png)

1. **New**를 누르거나 저장된 프로필 줄을 선택해 하단 편집 영역에서 연결 정보를 입력·수정합니다:
   - **Name**: `rubraspice.ini`의 INI 섹션 이름으로 저장되는 프로필 이름.
   - **Host**: SPICE 서버의 호스트 이름 또는 IPv4/IPv6 주소.
   - **Port**: SPICE TCP/TLS 포트 (`1..65535`, 기본 `5900`).
   - **CA PEM**: **Verify TLS** 사용 시 검증할 CA PEM 인증서 파일 경로(선택).
   - **Verify TLS**: 기본 선택 상태입니다. 암묵적 평문 접속을 거부하므로 신뢰된 내부망 평문 서버에 접속할 때만 직접 체크를 해제하세요.
2. **Save Profile**을 누르면 실행 파일 옆의 `rubraspice.ini`에 저장됩니다. 비밀번호는 디스크에 절대 저장되지 않습니다.
3. **Connect**를 눌러 마스킹된 비밀번호 입력 창을 엽니다.

## 비밀번호 인증

- **SPICE Authentication** 대화상자에서 SPICE 티켓 비밀번호를 입력하고(비밀번호가 없는 서버는 빈 칸) **Enter**(`Connect`)를 누르세요.
- RubraSpice는 1024-bit RSA-OAEP-SHA1 티켓 암호화로 Main, Display, Cursor, Inputs 채널을 연결한 뒤 임시 UTF-16/UTF-8 비밀번호 버퍼를 `SecureZeroMemory`와 `proven_mem_wipe`로 즉시 소거합니다.

![접속 목록 창 위에 열린 마스킹된 SPICE 비밀번호 입력 창](../../../../screenshots/password-modal.png)
