# 뷰어와 조작

인증이 완료되면 접속 목록 창이 숨겨지고 Per-Monitor v2 DPI를 인식하는 뷰어 창이 열려 Direct3D 11 / DXGI(WARP 및 Win32 GDI `StretchDIBits` 자동 폴백 지원, **Global Settings**에서 `renderer=auto|d3d11|gdi` 선택 가능)로 게스트 화면을 출력합니다.

![상단 SlitGUI 툴바 아래에 원격 데스크톱 화면을 렌더링한 RubraSpice 뷰어 창](../../../../screenshots/viewer-toolbar.png)

## 상단 툴바

뷰어 창 상단에는 `slit_gui_lib` 기반 컴팩트 7개 컨트롤 툴바(**Pin**, **Fit**, **F**/**W**, **Size**, **Res.**, **M**, **✕**)가 배치됩니다. 덜 쓰는 명령은 **M** 메뉴에 있습니다(아래 표의 *M →* 줄). 창이 좁아 여러 줄로 감기면 마우스 휠로 1줄씩 스크롤합니다:

| 컨트롤 | 동작 |
|---|---|
| **Pin** | 기본값은 상단 고정(100 % 배율에서 28 px 한 줄; 전체 화면에서는 비활성). 고정을 끄면 아래의 툴바 손잡이로 툴바를 엽니다. 손잡이를 끄면 대신 마우스를 맨 위 `6`픽셀로 올릴 때 가운데에 플로팅 툴바가 나타납니다. |
| **Fit** | 화면 모드 메뉴를 엽니다: *Fit to Window (Keep Aspect Ratio)*(비율 유지 맞춤), *1:1 Pixels (Scroll)*(원본 크기, 스크롤), *Stretch to Window*(창에 꽉 채움), *Integer Zoom (1x/2x/3x)*(정수 배율), *Guest Resolution Follows the Window*(창 크기에 맞춰 게스트 해상도 자동 조절, 게스트 `vdagent` 필요), *Fixed Guest Resolution...*(고정 해상도, **Res.** 창), 그리고 체크 항목 *Keep Aspect Ratio When Resizing the Window*: 켜면 창 가장자리를 끌어도 게스트 화면 비율이 유지되고, 켜는 순간 창도 그 비율로 맞춰집니다(전체 화면과 게스트가 창을 따라가는 모드에서는 비활성). 선택은 `rubraspice.ini`에 저장됩니다. |
| **F** / **W** | 전체 화면을 전환합니다(`Ctrl+Alt+Enter`와 동일). 창 모드에서는 **F**(Fullscreen), 전체 화면에서는 **W**(Window)로 표시됩니다. |
| **Size** | 창을 게스트 화면에 맞춥니다: 모니터 작업 영역에 들어가면 게스트 크기 그대로(1:1), 아니면 같은 비율로 들어가는 가장 큰 크기로 맞춥니다. 전체 화면과 게스트가 창을 따라가는 모드에서는 비활성입니다. |
| **Res.** | **Display & Resolution** 창을 열어 스케일 모드, 모니터 선택(`1..4`), 강제 게스트 해상도(`VD_AGENT_MONITORS_CONFIG` 프리셋·직접 입력), 전체 화면(`Ctrl+Alt+Enter`), **Ctrl+Alt+Del**, **Session Info**, **Messages & Log**, **USB Devices...**, **Received Files**, **Global Settings**에 접근합니다. |
| **M** | 나머지 명령을 묶은 메뉴를 엽니다: 입력(*Passthrough Input (Key)*, *Send Ctrl+Alt+Del*, *Redraw Guest Screen*), 클립보드와 파일(*Clipboard Sync*, *Upload Files to the Guest...*, *Open the Shared Folder*, *Open the Received Files Folder*, *Cancel the Active Transfer*), *USB Devices...*, *Always on Top*, 정보(*Session Info...*, *Messages & Log...*, *Global Settings...*, *Help: Guest Setup...*). 제목 표시줄 창 메뉴의 모든 명령을 한 번씩 담고 있습니다. *Redraw Guest Screen*은 Windows 게스트가 화면 절전에서 돌아온 뒤 검거나 조각조각 보일 때(바뀐 곳만 다시 그리기 때문) 씁니다. 게스트 해상도를 잠깐 8픽셀 좁혔다가 되돌려 게스트가 화면 전체를 다시 그리게 합니다. 게스트 에이전트와 게스트 모니터 1개가 필요하고, 게스트 화면이 한 번 깜박입니다. |
| **✕** (Disconnect) | 눌린 키·버튼을 일괄 해제하고 워커 스레드와 SPICE 채널을 종료해 접속 목록 창으로 돌아갑니다. |
| *M →* **Passthrough Input (Key)** | **Passthrough Input (`Ctrl+Alt+F12`)**: `Win`·`Alt+Tab`·`Alt+Esc`·`Alt+F4`·`PrintScreen` 등 시스템 키를 `WH_KEYBOARD_LL`로 게스트에 전달합니다. 서버(상대) 마우스 모드에서는 포인터를 뷰어 안에 가두며, 클라이언트(절대) 마우스 모드에서는 전체 화면에서도 상하좌우 다른 모니터로 자유롭게 이동합니다. 켜져 있으면 메뉴에 체크 표시가 붙습니다. |
| *M →* **Clipboard Sync** | 게스트 `vdagent` 클립보드 연동 켜기/끄기(켜져 있으면 체크 표시, 게스트 에이전트가 연결되지 않았으면 회색으로 비활성). |
| *M →* **Upload Files to the Guest...** | Windows 기본 파일 열기 대화상자(`GetOpenFileNameW`)로 파일을 선택해 `vdagent`로 업로드합니다(뷰어 창 드래그 앤 드롭도 지원, 폴더는 건너뛰며 결과는 **Messages & Log**에 표시). 저장 위치는 게스트 `vdagent`가 정하며 사용자 Downloads 폴더입니다(Linux는 `~/Downloads`, Windows는 2019년 11월 이후 에이전트부터이며 탐색기로 폴더를 열어 줌). 그보다 오래된 Windows 에이전트는 바탕 화면에 저장하므로 게스트 도구를 다시 설치해 업데이트하세요. |
| *M →* **Open the Shared Folder** | WebDAV 공유 폴더(**Settings** → *Enable WebDAV folder sharing* / *Shared folder*)를 탐색기로 엽니다. 게스트 안에서는 `spice-webdavd`가 같은 폴더를 네트워크 드라이브(Windows) 또는 *Spice client folder*(Linux)로 보여 주므로, 여기에 파일을 복사해 게스트와 호스트 사이에 주고받습니다. 게스트가 쓰려면 *Read-only share*를 해제하세요. 공유가 꺼져 있으면 **Settings**를 열지 묻고, 변경은 다음 접속부터 적용됩니다. 마우스를 올리면 상태(Off / Waiting / Read-only / Read/Write)가 표시됩니다. 게스트가 스스로 보낸 파일은 `download_dir`(또는 `<실행폴더>\downloads`)에 저장되며, **Res.** → **Received Files**(전체 화면에서도 가능) 또는 창 메뉴 → *Open Received Files Folder*로 열 수 있습니다. 접속 중에는 게스트가 실제로 보고 있는 폴더를 열며, 접속 후 바뀐 설정은 표시만 하고 다시 접속해야 적용됩니다. |
| *M →* **Messages & Log...** | **Messages & Log** 창을 엽니다. |
| *M →* **Help: Guest Setup...** | **Guest Setup** 창을 엽니다. 매초 갱신되는 점검 목록(SPICE `vdagent`, 공유 폴더(WebDAV), 오디오 재생, 마이크)과 단계별 설치 안내를 보여 줍니다: `virtio-win.iso`를 VM CD-ROM으로 연결 → `virtio-win-guest-tools.exe` 실행(virtio 드라이버, QXL, QEMU 게스트 에이전트, SPICE `vdagent`), **Share**용 `spice-webdavd`, 오디오용 Intel HDA 사운드 장치. 버튼으로 virtio-win과 SPICE 다운로드 페이지를 호스트 브라우저에서 엽니다. 창 메뉴 → *Guest Setup Help...*로도 열 수 있습니다. 호스트 쪽 절차(사운드 장치, TrueNAS SCALE·libvirt 공유 폴더 포트)는 [게스트·호스트 설정](05-guest-and-host-setup.md)을 보십시오. |
| *M →* **Always on Top** | 세션 창을 다른 창들 위에 유지합니다(켜져 있으면 체크 표시). 이번 세션 동안 유지되며 전체 화면에서 돌아와도 유지됩니다. |

### 툴바 손잡이

툴바를 고정하지 않았을 때(전체 화면 포함) 뷰어 가장자리에 세 줄이 그려진 작은 반투명 상자가 붙어 있습니다. 손가락으로 툴바를 여는 방법이며, 전체 화면에서는 마우스로도 씁니다.

- **누르기**: 그 가장자리에 툴바가 열립니다. 위·아래 가장자리에서는 가로 한 줄, 왼쪽·오른쪽에서는 세로 한 줄입니다. 상자를 다시 누르거나, 게스트 화면 아무 곳이나 누르거나(그 누름은 게스트로 보내지 않습니다), 버튼을 하나 쓰면 닫힙니다.
- **끌기**: 손가락이나 포인터를 따라오다가 놓으면 가장 가까운 가장자리에 붙습니다. 가장자리와 그 위치는 `rubraspice.ini`(`toolbar_handle_edge`, `toolbar_handle_pos`)에 저장됩니다.
- 상자 아래의 게스트 화면은 누를 수 없으니 상자를 옮기십시오. 서버(상대) 마우스 모드에서 **Key**가 포인터를 게스트 안에 가두고 있을 때는 먼저 `Ctrl+Alt+F12`로 푸십시오.
- **Global Settings** → *Toolbar handle*에서 끌 수 있습니다(`toolbar_handle=0`). 끄면 맨 위 가장자리 마우스 호버가 대신 동작합니다. 둘 중 하나만 동작합니다. 툴바를 고정하면 숨겨집니다.

게스트 해상도는 뷰어 창 제목(`RubraSpice - <프로필> (WxH)`)에 표시되며, 오류 및 이벤트 메시지는 별도 **Messages & Log** 창에, 실시간 RX/TX 전송률·활성 렌더러(`D3D11`/`WARP`/`GDI`)·인증 방식(`SPICE Ticket` 또는 `SASL (mech, SSF=...)`)·코덱 통계는 **Session Info** 창에 표시됩니다.

## 멀티모니터·오디오·공유 폴더·스마트카드·USB

- **멀티모니터**: 최대 4개 게스트 디스플레이를 지원합니다(`win_viewer_sub.c`). 보조 디스플레이는 각각 Per-Monitor DPI v2 창으로 열리며 `MONITORS_CONFIG`로 전체 가상 화면 배치를 협상합니다. **Res.** → *Monitors*에서 게스트가 쓸 모니터 수를 정합니다(게스트 에이전트 필요, QXL 장치가 하나인 Windows 게스트는 1개). *Monitor windows*에서 *Each monitor in its own window*(기본: 모니터마다 창)와 *One window, switch monitors*(창 하나로 전환)를 고릅니다. 창 하나로 전환하면 세션 창이 *Show monitor*에서 고른 모니터를 보여 주고 제목에 표시합니다(`- Monitor 2`). 이 선택은 저장됩니다(`monitors_one_window`). 게스트 모니터가 여럿이면 Auto-Resize Guest는 해상도를 요청하지 않습니다. 모니터 하나짜리 요청이 나머지 모니터를 꺼 버리기 때문입니다.
- **오디오 (`Playback` / `Record`)**: WASAPI로 게스트 소리를 재생하고 마이크를 보냅니다. 내장 Opus 코덱으로 압축하므로(방향마다 1.5 Mbit/s 대신 약 0.1 Mbit/s) 모든 Windows에서 똑같이 동작하고, 서버에 Opus가 없으면 PCM을 씁니다(**Global Settings**에서 활성화/해제 가능).
- **공유 폴더 및 스마트카드**: 지정한 로컬 폴더(`shared_dir`)를 `spice-webdavd` HTTP/1.1로 공유(읽기 전용/읽기-쓰기)하고 Windows `winscard.dll`을 통해 로컬 PC/SC 스마트카드 리더기를 게스트로 전달합니다.
- **USB 리디렉션 및 HiDPI 동기화**: **Global Settings**에서 Host <-> Guest **HiDPI Sync**(`logical`, `guest_native`, `client_only`)를 선택할 수 있습니다. **USB Devices...** 창은 `UsbDkHelper.dll`로 연결된 USB 장치를 나열하며, 미설치 시 **Get UsbDk...**(링크와 주소 복사 버튼이 있는 다운로드 안내)를 보여 줍니다.

## 키보드·마우스·커서 전달

- **키보드**: `WM_KEYDOWN` / `WM_SYSKEYDOWN` / `WM_KEYUP` / `WM_SYSKEYUP` 메시지를 PC XT Set 1 스캔코드로 변환하며 `VK_NUMLOCK` 비확장 예외와 한국어 한/영(`0xf2`)·한자(`0xf1`) 키를 지원합니다.
- **키 눌림 고정 방지**: `rs_input_tracker_t`가 눌린 키·버튼을 추적해 다른 앱으로 포커스를 전환하거나 **Disconnect** 시 일괄 해제합니다(자식 툴바 버튼 클릭 시에는 **Key** 상태가 유지됩니다).
- **마우스 및 커서**: 클라이언트(절대) 마우스 모드에서는 전체 화면에서도 호스트 포인터를 가두지 않아 상하좌우 어느 방향의 다른 모니터로든 자유롭게 이동할 수 있으며, 뷰어 안의 좌표는 5종 스케일링 레이아웃(`rs_compute_viewport_layout` / `rs_map_client_to_guest_viewport`)에 맞춰 게스트로 매핑됩니다. 서버(상대) 마우스 모드에서는 캡처 상태에서 포인터를 가두고 상대 이동량을 전송합니다(`Ctrl+Alt+F12`로 해제). 게스트 커서는 네이티브 Win32 `HCURSOR`로 동기화됩니다.
