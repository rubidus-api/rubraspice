# 시작하기

RubraSpice는 `proven_c_lib`, `slit_gui_lib`, 직접적인 Win32/WinAPI만을 사용해 ISO C23으로 작성된 정적 링크 Windows x64 SPICE 클라이언트입니다. GTK, GLib, GStreamer 또는 `spice-client-glib` 런타임이 필요하지 않습니다.

## 요구 사항

- **운영체제**: Windows 10 또는 Windows 11 (x64), 모든 창과 대화상자에서 Per-Monitor DPI v2 지원.
- **네트워크**: 검증된 TLS, SPICE 티켓 인증(`AUTH_SPICE`) 또는 SASL(`AUTH_SASL`: Kerberos `GSSAPI` / `PLAIN`)로 설정된 QEMU/KVM SPICE 서버.
- **USB 리디렉션(선택)**: Windows 호스트에 오픈소스 [`daynix/UsbDk`](https://github.com/daynix/UsbDk)(Apache-2.0) 드라이버 설치가 필요합니다. 최신 설치 파일 [`UsbDk_1.0.22_x64.msi`](https://github.com/daynix/UsbDk/releases/download/v1.00-22/UsbDk_1.0.22_x64.msi)를 내려받아(다른 빌드와 새 버전은 [릴리스 페이지](https://github.com/daynix/UsbDk/releases/latest)) 실행하고 관리자 확인을 승인하세요. **USB Devices...** 창의 **Get UsbDk...**와 **Guest Setup Help**의 **UsbDk (this PC)...** 버튼은 이 순서와 함께 브라우저로 여는 링크, 주소 복사 버튼을 보여 줍니다. RubraSpice가 설치 파일을 직접 내려받거나 실행하지는 않습니다.
- **다운로드**: GitHub 릴리즈 페이지에서 단일 Windows x64 실행 파일(`rubraspice-0.2.20-win-x64.exe`)을 내려받아 바로 실행하세요. 압축 해제, 별도 설치 프로그램, 외부 DLL이 모두 필요 없습니다.

## 접속 목록 창

프로그램을 실행하면 `slit_gui_lib`로 만든 **RubraSpice - Connections** 창이 열립니다:

![저장된 프로필 목록과 편집 영역을 보여 주는 RubraSpice 접속 목록 창](../../../../screenshots/connections-panel.png)

1. **New**를 누르거나 아래쪽 **Saved Connections** 목록의 줄을 선택해, 위쪽 **Profile Details**에서 연결 정보를 입력·수정합니다:
   - **Name**: `rubraspice.ini`의 INI 섹션 이름으로 저장되는 프로필 이름.
   - **Host**: SPICE 서버의 호스트 이름 또는 IPv4/IPv6 주소.
   - **Port**: SPICE TCP/TLS 포트 (`1..65535`, 기본 `5900`).
   - **CA PEM**: **Verify TLS** 사용 시 검증할 CA PEM 인증서 파일 경로(선택).
   - **Verify TLS**: 기본 선택 상태입니다. 암묵적 평문 접속을 거부하므로 신뢰된 내부망 평문 서버에 접속할 때만 직접 체크를 해제하세요.
   - **Tunnel**: 선택 사항입니다. **Import .conf...**를 누르면 이 프로필이 RubraSpice 내장 WireGuard 클라이언트를 거쳐 접속합니다(프로필과 보안, WireGuard 터널 참고).
2. **Save Profile**을 누르면 실행 파일 옆의 `rubraspice.ini`에 저장됩니다. 비밀번호는 디스크에 절대 저장되지 않습니다.
3. **Connect**를 눌러 자격 증명 및 SASL 인증 대화상자를 엽니다.

**Duplicate**는 고른 프로필을 `<이름> (copy)`라는 새 초안으로 복사합니다. 이름을 바꾸고 **Save Profile**을 누르세요. **Delete** 또는 목록 줄 끝의 **✕**는 그 프로필을 지우기 전에 확인을 받습니다. 목록 줄의 **▲**와 **▼**는 그 연결을 한 칸 위나 아래로 옮기며, 바뀐 순서는 바로 저장됩니다. **Settings**는 **Global Settings** 창(새 프로필 기본값, 화면, 클립보드·파일, 공유 폴더, 장치, 로그)을 엽니다. 두 창 모두 입력 중인 칸 밖을 클릭하면 먼저 입력이 확정되므로, 입력한 뒤에는 버튼을 한 번 더 누르십시오. `Esc`는 입력을 취소하고, 한 번 더 누르면 창을 닫습니다.

## 자격 증명 및 SASL 인증

- **SPICE Authentication** 창에서 일반 SPICE 티켓 비밀번호를 쓸 때는 **Username**을 비워 두고 비밀번호만 입력하세요. 현재 Windows Kerberos 티켓(`spice/<host>`)으로 SSO 로그인하려면 두 칸을 비우고 **Prefer SASL / Kerberos (SSO)**를 체크한 뒤 **Connect**를 누릅니다.
- 수동 SASL 자격 증명(`Kerberos` `GSSAPI` 또는 검증 TLS 위 `PLAIN`)이 필요할 때는 **Username**(`user@REALM`, `DOMAIN\user` 등)과 **Password**를 입력한 뒤 **Enter**(`Connect`)를 누릅니다.
- RubraSpice는 입력 직후 편집 컨트롤을 비우고 `SecureZeroMemory`와 `proven_mem_wipe`로 임시 UTF-16/UTF-8 자격 증명 버퍼를 메모리에서 즉시 소거합니다.

![접속 목록 창 위에 열린 SPICE 자격 증명 및 SASL 인증 대화상자](../../../../screenshots/password-modal.png)
