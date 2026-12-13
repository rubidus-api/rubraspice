# 뷰어와 조작

인증이 완료되면 접속 목록 창이 숨겨지고 Per-Monitor v2 DPI를 인식하는 Win32 GDI(`StretchDIBits`) 뷰어 창이 열립니다.

![상단 SlitGUI 툴바 아래에 원격 데스크톱 화면을 렌더링한 RubraSpice 뷰어 창](../../../../screenshots/viewer-toolbar.png)

## 상단 툴바

뷰어 창 상단에는 `slit_gui_lib` 기반 자식 툴바가 배치됩니다:

| 컨트롤 | 동작 |
|---|---|
| **Pin** | 기본값은 상단 고정(`38` DIPs 여백)입니다. 고정을 끄면 게스트 화면이 창 상단까지 가득 차며, 마우스를 맨 위 `6`픽셀 이내로 올릴 때만 가운데에 플로팅 툴바가 나타납니다. |
| **Fullscreen** | 테두리 없는 모니터 전체 화면 모드를 켜거나 끕니다(`Ctrl+Alt+Enter`). 전체 화면에서도 화면 상단에 마우스를 올리면 툴바가 나타납니다. |
| **Ctrl+Alt+Del** | 로컬 Windows 보안 주의 시퀀스를 건드리지 않고 게스트에 XT make/break 시퀀스(`Ctrl`, `Alt`, `Delete`)를 전달합니다. 단축키: `Ctrl+Alt+End` 또는 `Ctrl+Alt+Insert`. |
| **Fit** | 종횡비를 유지해 창 크기에 맞춥니다(여백은 어두운 배경). 끄면 `1:1` 원본 픽셀 비율로 표시합니다. |
| **Capture** | 마우스 포인터를 뷰어 안에 가두고(`ClipCursor`), 포그라운드 `WH_KEYBOARD_LL` 후킹으로 `Win`·`Alt+Tab`·`Alt+Esc`·`Alt+F4` 등 시스템 키를 게스트로 전달합니다(`Ctrl+Alt+F12` 전환, 전체 화면에서는 자동 활성화). |
| **Log** | `[YY-MM-DD HH:MM:SS]` 타임스탬프와 상세 오류 원인을 조회하는 멀티라인 읽기 전용 `EDIT` 로그 창(**Copy All**, **Clear** 포함)을 엽니다. |
| **Disconnect** | 눌린 키·버튼을 모두 해제한 뒤 워커 스레드와 SPICE 채널을 안전하게 종료하고 접속 목록 창으로 돌아갑니다. |

툴바 오른쪽 상태 영역에는 현재 게스트 해상도와 연결 상태(예: `2560x1600 | Connected`)가 표시됩니다.

## 키보드·마우스·커서 전달

- **키보드**: `WM_KEYDOWN` / `WM_SYSKEYDOWN` / `WM_KEYUP` / `WM_SYSKEYUP` 메시지를 PC XT Set 1 스캔코드로 변환합니다. `VK_NUMLOCK`의 비확장 코드 예외와 한국어 한/영(`0xf2`)·한자(`0xf1`) 키를 지원합니다.
- **키 눌림 고정 방지**: `rs_input_tracker_t`가 눌린 모든 스캔코드와 마우스 버튼을 추적합니다. 창이 포커스를 잃거나(`WM_KILLFOCUS`, `WM_ACTIVATE(WA_INACTIVE)`) 연결을 끊으면 즉시 일괄 해제 메시지를 보냅니다.
- **마우스 및 커서**: 클라이언트 마우스 모드에서는 `rs_compute_fit_rect` / `rs_map_client_to_guest`로 게스트 좌표를 매핑하고, 상대 모드에서는 캡처 상태의 이동량을 전송합니다. 게스트 커서(`ALPHA`, `MONO`, `COLOR32` 및 32슬롯 / 4 MiB 캐시)는 핫스팟이 반영된 네이티브 `HCURSOR`로 동기화됩니다.
