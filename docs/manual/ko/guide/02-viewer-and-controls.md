# 뷰어와 조작

인증이 완료되면 접속 목록 창이 숨겨지고 Per-Monitor v2 DPI를 인식하는 뷰어 창이 열려 Direct3D 11 / DXGI(WARP 및 Win32 GDI `StretchDIBits` 자동 폴백 지원, **Global Settings**에서 `renderer=auto|d3d11|gdi` 선택 가능)로 게스트 화면을 출력합니다.

![상단 SlitGUI 툴바 아래에 원격 데스크톱 화면을 렌더링한 RubraSpice 뷰어 창](../../../../screenshots/viewer-toolbar.png)

## 상단 툴바

뷰어 창 상단에는 `slit_gui_lib` 기반 컴팩트 11개 컨트롤 툴바가 배치됩니다(체크박스 4개 + 버튼 7개, 창이 좁아 여러 줄로 감길 때 마우스 휠로 1줄씩 스크롤 지원):

| 컨트롤 | 동작 |
|---|---|
| **Pin** | 기본값은 상단 고정(100 % 배율에서 28 px 한 줄; 전체 화면에서는 비활성). 고정을 끄면 아래의 툴바 손잡이로 툴바를 엽니다. 손잡이를 끄면 대신 마우스를 맨 위 `6`픽셀로 올릴 때 가운데에 플로팅 툴바가 나타납니다. |
| **Fit** | 종횡비 맞춤(`Fit`)과 스크롤 가능한 원본(`1:1`) 모드를 빠르게 전환합니다. `Stretch`·`Integer`·`Auto-Resize Guest` 모드는 **Res.**에서 선택합니다. |
| **F** / **W** | 전체 화면을 전환합니다(`Ctrl+Alt+Enter`와 동일). 창 모드에서는 **F**(Fullscreen), 전체 화면에서는 **W**(Window)로 표시됩니다. |
| **Key** | **Passthrough Input (`Ctrl+Alt+F12`)**: 포인터를 뷰어 안에 가두고 `Win`·`Alt+Tab`·`Alt+Esc`·`Alt+F4`·`PrintScreen` 등 시스템 키를 `WH_KEYBOARD_LL`로 게스트에 전달합니다(마우스 오버 시 영문 툴팁 안내). |
| **Clip.** | 게스트 `vdagent` 클립보드 연동 상태 표시 및 전환(게스트 에이전트 미연결 시 비활성, 연결 시 활성/일시중지 및 상세 툴팁 표시). |
| **✕** (Disconnect) | 눌린 키·버튼을 일괄 해제하고 워커 스레드와 SPICE 채널을 종료해 접속 목록 창으로 돌아갑니다. |
| **Res.** | **Display & Resolution** 창을 열어 스케일 모드, 모니터 선택(`1..4`), 강제 게스트 해상도(`VD_AGENT_MONITORS_CONFIG` 프리셋·직접 입력), 전체 화면(`Ctrl+Alt+Enter`), **Ctrl+Alt+Del**, **Session Info**, **Messages & Log**, **USB Devices...**, **Received Files**, **Global Settings**에 접근합니다. |
| **Up** | Windows 기본 파일 열기 대화상자(`GetOpenFileNameW`)로 파일을 선택해 `vdagent`로 업로드합니다(뷰어 창 드래그 앤 드롭도 지원, 폴더는 건너뛰며 결과는 **Messages & Log**에 표시). 저장 위치는 게스트 `vdagent`가 정하며 사용자 Downloads 폴더입니다(Linux는 `~/Downloads`, Windows는 2019년 11월 이후 에이전트부터이며 탐색기로 폴더를 열어 줌). 그보다 오래된 Windows 에이전트는 바탕 화면에 저장하므로 게스트 도구를 다시 설치해 업데이트하세요. |
| **Share** | WebDAV 공유 폴더(**Settings** → *Enable WebDAV folder sharing* / *Shared folder*)를 탐색기로 엽니다. 게스트 안에서는 `spice-webdavd`가 같은 폴더를 네트워크 드라이브(Windows) 또는 *Spice client folder*(Linux)로 보여 주므로, 여기에 파일을 복사해 게스트와 호스트 사이에 주고받습니다. 게스트가 쓰려면 *Read-only share*를 해제하세요. 공유가 꺼져 있으면 **Settings**를 열지 묻고, 변경은 다음 접속부터 적용됩니다. 마우스를 올리면 상태(Off / Waiting / Read-only / Read/Write)가 표시됩니다. 게스트가 스스로 보낸 파일은 `download_dir`(또는 `<실행폴더>\downloads`)에 저장되며, **Res.** → **Received Files**(전체 화면에서도 가능) 또는 창 메뉴 → *Open Received Files Folder*로 열 수 있습니다. 접속 중에는 게스트가 실제로 보고 있는 폴더를 열며, 접속 후 바뀐 설정은 표시만 하고 다시 접속해야 적용됩니다. |
| **Log** | **Messages & Log** 창을 엽니다. |
| **?** | **Guest Setup** 창을 엽니다. 매초 갱신되는 점검 목록(SPICE `vdagent`, 공유 폴더(WebDAV), 오디오 재생, 마이크)과 단계별 설치 안내를 보여 줍니다: `virtio-win.iso`를 VM CD-ROM으로 연결 → `virtio-win-guest-tools.exe` 실행(virtio 드라이버, QXL, QEMU 게스트 에이전트, SPICE `vdagent`), **Share**용 `spice-webdavd`, 오디오용 Intel HDA 사운드 장치. 버튼으로 virtio-win과 SPICE 다운로드 페이지를 호스트 브라우저에서 엽니다. 창 메뉴 → *Guest Setup Help...*로도 열 수 있습니다. 호스트 쪽 절차(사운드 장치, TrueNAS SCALE·libvirt 공유 폴더 포트)는 [게스트·호스트 설정](05-guest-and-host-setup.md)을 보십시오. |

### 툴바 손잡이

툴바를 고정하지 않았을 때(전체 화면 포함) 뷰어 가장자리에 세 줄이 그려진 작은 반투명 상자가 붙어 있습니다. 손가락으로 툴바를 여는 방법이며, 전체 화면에서는 마우스로도 씁니다.

- **누르기**: 그 가장자리에 툴바가 열립니다. 위·아래 가장자리에서는 가로 한 줄, 왼쪽·오른쪽에서는 세로 한 줄입니다. 상자를 다시 누르거나, 게스트 화면 아무 곳이나 누르거나(그 누름은 게스트로 보내지 않습니다), 버튼을 하나 쓰면 닫힙니다.
- **끌기**: 손가락이나 포인터를 따라오다가 놓으면 가장 가까운 가장자리에 붙습니다. 가장자리와 그 위치는 `rubraspice.ini`(`toolbar_handle_edge`, `toolbar_handle_pos`)에 저장됩니다.
- 상자 아래의 게스트 화면은 누를 수 없으니 상자를 옮기십시오. **Key**가 포인터를 게스트 안에 가두고 있을 때는 먼저 `Ctrl+Alt+F12`로 푸십시오.
- **Global Settings** → *Toolbar handle*에서 끌 수 있습니다(`toolbar_handle=0`). 끄면 맨 위 가장자리 마우스 호버가 대신 동작합니다. 둘 중 하나만 동작합니다. 툴바를 고정하면 숨겨집니다.

게스트 해상도는 뷰어 창 제목(`RubraSpice — <프로필> (WxH)`)에 표시되며, 오류 및 이벤트 메시지는 별도 **Messages & Log** 창에, 실시간 RX/TX 전송률·활성 렌더러(`D3D11`/`WARP`/`GDI`)·인증 방식(`SPICE Ticket` 또는 `SASL (mech, SSF=...)`)·코덱 통계는 **Session Info** 창에 표시됩니다.

## 멀티모니터·오디오·공유 폴더·스마트카드·USB

- **멀티모니터**: 최대 4개 게스트 디스플레이를 지원합니다(`win_viewer_sub.c`). 보조 디스플레이는 각각 Per-Monitor DPI v2 창으로 열리며 `MONITORS_CONFIG`로 전체 가상 화면 배치를 협상합니다.
- **오디오 (`Playback` / `Record`)**: WASAPI 출력/녹음과 Windows Media Foundation `MSOpusDecoder`(RFC 7845 `OpusHead`) 또는 원시 PCM 폴백으로 오디오를 재생·전송합니다(**Global Settings**에서 활성화/해제 가능).
- **공유 폴더 및 스마트카드**: 지정한 로컬 폴더(`shared_dir`)를 `spice-webdavd` HTTP/1.1로 공유(읽기 전용/읽기-쓰기)하고 Windows `winscard.dll`을 통해 로컬 PC/SC 스마트카드 리더기를 게스트로 전달합니다.
- **USB 리디렉션 및 HiDPI 동기화**: **Global Settings**에서 Host <-> Guest **HiDPI Sync**(`logical`, `guest_native`, `client_only`)를 선택할 수 있습니다. **USB Devices...** 창은 `UsbDkHelper.dll`로 연결된 USB 장치를 나열하며, 미설치 시 **Install UsbDk...** 콘솔 안내를 제공합니다.

## 키보드·마우스·커서 전달

- **키보드**: `WM_KEYDOWN` / `WM_SYSKEYDOWN` / `WM_KEYUP` / `WM_SYSKEYUP` 메시지를 PC XT Set 1 스캔코드로 변환하며 `VK_NUMLOCK` 비확장 예외와 한국어 한/영(`0xf2`)·한자(`0xf1`) 키를 지원합니다.
- **키 눌림 고정 방지**: `rs_input_tracker_t`가 눌린 키·버튼을 추적해 다른 앱으로 포커스를 전환하거나 **Disconnect** 시 일괄 해제합니다(자식 툴바 버튼 클릭 시에는 **Key** 상태가 유지됩니다).
- **마우스 및 커서**: 클라이언트 마우스 모드에서는 5종 스케일링 레이아웃(`rs_compute_viewport_layout` / `rs_map_client_to_guest_viewport`)에 맞춰 좌표를 매핑하며, 상대 모드에서는 캡처 상태에서 이동량을 전송합니다. 게스트 커서는 네이티브 Win32 `HCURSOR`로 동기화됩니다.
