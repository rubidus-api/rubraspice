# 게스트·호스트 설정

RubraSpice의 부가 기능은 VM 쪽 준비가 필요합니다. 클립보드·파일 업로드·자동 해상도는 **게스트**에 설치하는 에이전트가, 소리와 공유 폴더는 **호스트**가 VM에 붙여 주는 장치가 필요합니다. 뷰어 툴바의 **M** → *Help: Guest Setup...*(**Guest Setup** 창)은 현재 접속에서 무엇이 동작하고 무엇이 빠졌는지를 매초 보여 주며, 이 장과 같은 안내를 주제별 목록(개요, 내려받기, Windows 게스트, Linux 게스트, 공유 폴더, 소리, 동영상 스트리밍, 호스트, 로그)으로 담고 있습니다. 창 안의 링크는 클릭하면 브라우저로 열리고, 선택한 뒤 `Ctrl+C`로 복사할 수 있습니다.

| 기능 | 필요한 것 | 어디서 |
|---|---|---|
| 클립보드(*Clipboard Sync*), 파일 업로드(*Upload Files*, 끌어 놓기), 자동 해상도(**Fit** 메뉴) | SPICE `vdagent` | 게스트 (virtio-win guest tools) |
| 공유 폴더(*Open the Shared Folder*) | `spice-webdavd` 서비스 + `org.spice-space.webdav.0` 포트 | 게스트 + 호스트 |
| 소리 재생 / 마이크 | Intel HDA 사운드 장치(SPICE 오디오 백엔드) | 호스트 |
| 화면 | QXL 또는 virtio-gpu (2D) | 게스트 드라이버 |
| 부드러운 동영상 전송 | SPICE `streaming-video=filter` (+ H.264 등은 서버의 GStreamer) | 호스트 |
| USB 장치 전달(**USB Devices...**) | UsbDk | RubraSpice를 실행하는 이 PC |

## 내려받기 링크

모두 공식 배포처의 직접 링크입니다(이 판이 나올 때 확인한 최신 버전, `latest`가 붙은 링크는 항상 최신본).

**Windows 게스트 안에 설치**

| 파일 | 용도 | 링크 |
|---|---|---|
| `virtio-win-guest-tools.exe` | virtio 드라이버 전체 + QXL + QEMU 게스트 에이전트 + SPICE vdagent (권장) | <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/stable-virtio/virtio-win-guest-tools.exe> |
| `virtio-win.iso` | 같은 드라이버를 CD-ROM으로 (Windows 설치 중 디스크·네트워크 드라이버) | <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/stable-virtio/virtio-win.iso> |
| virtio-win 최신(덜 검증됨) | 새 Windows 버전용 | <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/latest-virtio/> |
| `spice-guest-tools-latest.exe` | spice-space.org의 예전 통합 설치본(QXL + vdagent) | <https://www.spice-space.org/download/windows/spice-guest-tools/spice-guest-tools-latest.exe> |
| `spice-vdagent-x64-0.10.0.msi` | vdagent만 (x86: 파일 이름의 `x64` → `x86`) | <https://www.spice-space.org/download/windows/vdagent/vdagent-win-0.10.0/spice-vdagent-x64-0.10.0.msi> |
| `QxlWddmDod_0.21.0.0_x64.msi` | QXL 화면 드라이버만 | <https://www.spice-space.org/download/windows/qxl-wddm-dod/qxl-wddm-dod-0.21/QxlWddmDod_0.21.0.0_x64.msi> |
| `spice-webdavd-x64-latest.msi` | 공유 폴더 서비스 (x86: `x86`) | <https://www.spice-space.org/download/windows/spice-webdavd/spice-webdavd-x64-latest.msi> |

**RubraSpice를 실행하는 이 PC에 설치 (게스트 아님)**

| 파일 | 용도 | 링크 |
|---|---|---|
| `UsbDk_1.0.22_x64.msi` | **USB Devices...**로 USB 장치를 게스트에 넘길 때 필요 (32비트 Windows는 `x86`) | <https://www.spice-space.org/download/windows/usbdk/UsbDk_1.0.22_x64.msi> |

전체 목록: <https://www.spice-space.org/download/windows/> · <https://www.spice-space.org/download.html> · <https://fedorapeople.org/groups/virt/virtio-win/direct-downloads/>

Linux 게스트는 따로 내려받지 않고 배포판 패키지를 씁니다(아래 Linux 게스트).

에이전트가 아직 없는 새 게스트에는 RubraSpice가 파일을 보낼 수 없습니다. `virtio-win.iso`를 VM의 CD-ROM으로 연결하거나, 게스트에 네트워크가 있으면 게스트에서 위 링크로 직접 받으십시오. vdagent가 동작한 뒤에는 설치 파일을 뷰어에 끌어 놓으면 게스트 사용자의 **다운로드** 폴더로 들어갑니다.

## Windows 10 / 11 게스트

### 1. Windows 설치 중 (VM 디스크나 네트워크가 virtio일 때만)

Windows에는 virtio 드라이버가 없어 설치 화면에서 디스크가 보이지 않습니다.

1. `virtio-win.iso`를 두 번째 CD-ROM으로 연결합니다. TrueNAS: *Virtual Machines → (VM) → Devices → Add → CD-ROM*.
2. "Windows를 설치할 위치"에서 **드라이버 로드 → 찾아보기**를 누르고 virtio CD에서 Windows 버전에 맞는 폴더를 고릅니다.

   | 폴더 | 장치 |
   |---|---|
   | `vioscsi\w11\amd64` | virtio-scsi 디스크 |
   | `viostor\w11\amd64` | virtio-blk 디스크 |
   | `NetKVM\w11\amd64` | virtio 네트워크(나중에 해도 됨) |

   Windows 10은 `w10`, Windows Server는 `2k22`/`2k25`를 고릅니다.

SATA(AHCI) 디스크와 e1000 네트워크를 쓰면 이 단계는 필요 없습니다.

### 2. 설치 후

1. 탐색기에서 virtio CD를 열고 `virtio-win-guest-tools.exe`를 실행합니다(또는 게스트에서 위 링크로 내려받음). virtio 드라이버(저장장치, NetKVM, 시리얼, 벌룬, 입력, GPU), QXL 화면 드라이버, QEMU 게스트 에이전트, SPICE vdagent가 설치됩니다. 드라이버 설치 확인 창은 모두 허용하고, 요청하면 다시 시작합니다.
2. RubraSpice로 다시 접속합니다. **Guest Setup**의 *SPICE vdagent*가 `[ OK ]`가 되고 **M** → *Clipboard Sync*를 쓸 수 있게 됩니다.

### 3. 확인 (관리자 PowerShell)

```powershell
Get-Service | Where-Object { $_.Name -match 'spice|qemu|vdagent' } | Format-Table Name,DisplayName,Status
```

SPICE 에이전트 서비스가 *Running*이어야 합니다. 장치 관리자에 노란 표시가 없어야 하고, 디스플레이 어댑터에 *Red Hat QXL controller*(또는 *Red Hat VirtIO GPU DOD*)가 보여야 합니다.

### 4. 되는 것

- 양방향 클립보드(**M** → *Clipboard Sync*): UTF-8 텍스트와 PNG 그림.
- **M** → *Upload Files to the Guest...*와 끌어 놓기: 파일이 게스트 사용자의 **다운로드** 폴더에 저장됩니다(2019년 말 이전의 오래된 에이전트는 바탕 화면).
- 창 크기에 맞춘 자동 해상도(**Fit** → *Guest Resolution Follows the Window*)와 **Res.**의 고정 해상도. QXL과 virtio-gpu는 2D 전용입니다.
- 게스트 → 이 PC 파일 이동은 공유 폴더(**M** → *Open the Shared Folder*)를 씁니다.

### 5. 문제 해결

- **M** → *Clipboard Sync*가 회색: 에이전트가 동작하지 않습니다. SPICE 에이전트 서비스를 다시 시작하거나 로그아웃 후 다시 로그인하십시오. 로그인 직후 로그의 `[vdagent] Disconnected` → `[vdagent] Connected`는 정상입니다.
- 해상도가 창을 따라가지 않음: 장치 관리자에서 QXL/virtio-gpu 드라이버를 확인하고 **Fit** → *Guest Resolution Follows the Window*를 고릅니다.
- 노란 표시 장치: *드라이버 업데이트 → 컴퓨터에서 찾아보기 → virtio CD*.

## Linux 게스트

드라이버(virtio, QXL, virtio-gpu, HDA 사운드)는 커널에 들어 있으므로 사용자 공간 에이전트만 설치합니다.

### 1. 설치

| 배포판 | 명령 |
|---|---|
| Debian / Ubuntu | `sudo apt install spice-vdagent spice-webdavd qemu-guest-agent` |
| Fedora / RHEL / Rocky / Alma | `sudo dnf install spice-vdagent spice-webdavd qemu-guest-agent` |
| openSUSE | `sudo zypper install spice-vdagent qemu-guest-agent` |
| Arch | `sudo pacman -S spice-vdagent qemu-guest-agent phodav` |

`spice-webdavd`는 phodav 프로젝트에서 나옵니다. `spice-webdavd` 패키지가 없는 배포판에서는 phodav를 찾으십시오.

### 2. 켜기

```bash
sudo systemctl enable --now spice-vdagentd
sudo systemctl enable --now spice-webdavd      # 공유 폴더
sudo systemctl enable --now qemu-guest-agent
```

사용자 쪽 에이전트(`spice-vdagent`)는 데스크톱 세션과 함께 시작하므로, 설치 후 한 번 로그아웃했다가 다시 로그인하십시오.

### 3. 확인

```bash
ls /dev/virtio-ports/
systemctl status spice-vdagentd
```

`com.redhat.spice.0`(vdagent 포트)이 있어야 하고, VM에 공유 폴더 포트가 있으면 `org.spice-space.webdav.0`도 보입니다. 그런 다음 RubraSpice로 다시 접속하면 *SPICE vdagent*가 `[ OK ]`가 됩니다.

### 4. 데스크톱 참고

- 클립보드와 자동 해상도는 X11(Xorg) 세션에서 가장 확실합니다. Wayland에서는 데스크톱 종류·버전에 따라 다르며, 클립보드 연동은 켜졌는데 붙여 넣기가 안 되면 로그인 화면에서 Xorg 세션을 골라 보십시오.
- *Upload Files*와 끌어 놓기로 보낸 파일은 사용자의 다운로드 폴더(XDG download 디렉터리)에 저장됩니다.
- 공유 폴더: GNOME 파일의 *다른 위치*에 "Spice client folder"가 보이며, 파일 관리자에서 `dav://localhost:9843/`을 열거나 `gio mount dav://localhost:9843/`으로 연결할 수 있습니다.
- 소리: PipeWire나 PulseAudio가 HDA 장치를 알아서 잡습니다.

## 호스트: TrueNAS SCALE 25.10 작업 순서

사운드 장치, 공유 폴더 포트, 동영상 스트리밍은 모두 VM 정의의 일부이므로 호스트에서 바꿉니다. TrueNAS의 VM 장치 메뉴에는 이 항목들이 없어서 VM의 `command_line_args`(API `vm.update`)로 QEMU 인수를 추가합니다. `virsh edit`로 바꾼 XML은 TrueNAS가 정의를 다시 만들 때 사라집니다. 25.04에서 만든 일부 레거시 VM은 Incus 기반이라 이 절차가 맞지 않습니다.

모든 변경은 **백업 → 덧붙이기 → 확인 → (필요하면) 복구** 순서로 합니다.

### 준비

TrueNAS Shell 또는 SSH에서 root로, **bash**에서 실행합니다. 같은 셸에서 이어서 진행하고, VM은 정상 종료합니다(절전·최대 절전이 아니라 QEMU 프로세스가 끝난 상태).

```bash
bash
umask 077
# TrueNAS는 libvirt 소켓 경로가 다릅니다
export LIBVIRT_DEFAULT_URI='qemu+unix:///system?socket=/run/truenas_libvirt/libvirt-sock'

midclt call vm.query | jq '.[] | {id,name,command_line_args}'   # 숫자 ID, 기존 추가 인수
virsh list --all                                                  # 도메인 이름

VM_ID=15                 # 예시: 반드시 바꾸십시오
DOMAIN='15_vm_example'   # 예시: 같은 VM이어야 합니다
```

### 백업

VM을 찾지 못하면 멈추고, 이미 있는 백업은 덮어쓰지 않습니다. 백업이 실패하면 다음 단계로 가지 마십시오.

```bash
BACKUP="/root/vm${VM_ID}-args-backup.json"
(
  set -euo pipefail
  set -o noclobber
  midclt call vm.query | jq -ce --argjson id "$VM_ID" '
    [.[] | select(.id == $id)]
    | if length != 1 then error("VM not found") else .[0] | {command_line_args} end
  ' > "$BACKUP"
)
jq . "$BACKUP"
```

백업에는 추가 인수만 들어 있습니다. VM 전체 구성이나 디스크 백업이 아닙니다.

### 덧붙이기

아래 절에서 고른 인수를 `EXTRA`에 넣고, 기존 인수 뒤에 붙입니다. 기존 인수는 그대로 남습니다. 같은 장치나 `-spice` 옵션이 이미 있으면 중복으로 붙이지 말고 먼저 검토하십시오.

```bash
NEW=$(midclt call vm.query | jq -ce --argjson id "$VM_ID" --arg x "$EXTRA" '
  .[] | select(.id == $id) | {command_line_args}
  | .command_line_args += (if .command_line_args == "" then $x else " " + $x end)
')
midclt call vm.update "$VM_ID" "$NEW"
midclt call vm.query | jq -r --argjson id "$VM_ID" '.[] | select(.id == $id) | .command_line_args'
midclt call vm.start "$VM_ID"
```

## 호스트: 사운드 장치 추가

소리는 게스트 드라이버 문제가 아니라 VM 정의에 사운드 장치가 있어야 합니다. 장치가 없으면 RubraSpice는 연결 시 다음을 기록하고, **Guest Setup** 점검 목록에도 같은 내용이 표시됩니다.

```text
[Playback] The VM has no SPICE sound device; add one on the host (M > Help: Guest Setup, 3 and 5)
```

Q35 머신(`pc-q35-*`)용 인수:

```bash
EXTRA='-audiodev spice,id=spiceaudio -device ich9-intel-hda,id=spicehda,bus=pcie.0,addr=0x1b -device hda-duplex,bus=spicehda.0,audiodev=spiceaudio'
```

`hda-duplex`는 재생과 마이크를 함께 제공합니다. **`bus=pcie.0,addr=0x1b`를 빼지 마십시오.** 주소를 고정하지 않으면 HDA 컨트롤러가 QXL 그래픽의 `00:01.0` 슬롯을 먼저 차지해 VM이 시작되지 않습니다.

```text
PCI: slot 1 function 0 not available for qxl-vga, in use by ich9-intel-hda,id=spicehda
```

`00:1b.0`이 비어 있는지 먼저 확인합니다(VM마다 다릅니다).

```bash
virsh dumpxml "$DOMAIN" | grep "address type='pci'" | grep "bus='0x00'"
```

XML에 이미 `<audio id='1' type='spice'/>`가 있으면 `-audiodev`를 새로 만들지 말고 기존 백엔드 ID(흔히 `audio1`)를 `audiodev=`에 씁니다.

확인:

- 호스트: `virsh qemu-monitor-command "$DOMAIN" --hmp 'info pci'`에 HDA 컨트롤러가 보입니다. 추가 인수로 만든 장치는 `virsh dumpxml`의 `<sound>`에는 나오지 않을 수 있습니다.
- 게스트: 장치 관리자에 *High Definition Audio Device*가 보입니다(Windows 내장 드라이버).
- RubraSpice: **Settings**에서 *Audio Playback (WASAPI)*, 마이크는 *Mic Recording (WASAPI)*를 켜고 다시 접속하면 로그에 `[Playback] Connected`가 찍힙니다.

### 일반 libvirt

TrueNAS가 아니라면 XML로 정의합니다. 인수 방식과 XML 방식을 동시에 쓰지 마십시오.

```xml
<sound model='ich9'>
  <codec type='duplex'/>
  <audio id='1'/>
  <address type='pci' domain='0x0000' bus='0x00' slot='0x1b' function='0x0'/>
</sound>
<audio id='1' type='spice'/>
```

## 호스트: 공유 폴더 포트 추가

공유 폴더(**M** → *Open the Shared Folder*)는 RubraSpice를 실행하는 PC의 폴더를 게스트에 네트워크 드라이브로 보여 줍니다(TrueNAS 데이터셋 공유가 아닙니다. 단순한 호스트–VM 파일 공유라면 SMB가 더 간단합니다). VM에는 `org.spice-space.webdav.0` 포트가, 게스트에는 `spice-webdavd`가 필요합니다. 포트가 없으면 다음이 기록됩니다.

```text
[WebDAV] The VM has no org.spice-space.webdav.0 port; add it on the host (M > Help: Guest Setup, 2 and 5)
```

libvirt XML(`<devices>` 안, virtio-serial 컨트롤러 필요):

```xml
<channel type='spiceport'>
  <source channel='org.spice-space.webdav.0'/>
  <target type='virtio' name='org.spice-space.webdav.0'/>
</channel>
```

QEMU 인수 방식(**TrueNAS에서는 아직 검증되지 않았습니다**. 실제 virtio-serial 컨트롤러 ID와 빈 포트 번호를 `info qtree`로 확인한 뒤 바꿔 쓰십시오):

```bash
EXTRA='-chardev spiceport,id=spicewebdav,name=org.spice-space.webdav.0 -device virtserialport,bus=virtio-serial0.0,nr=3,chardev=spicewebdav,name=org.spice-space.webdav.0'
```

시험 전에 새로 백업하면, 실패해도 사운드만 있던 값으로 되돌릴 수 있습니다.

게스트에서는 **SPICE downloads**에서 받은 `spice-webdavd`를 설치하고, 관리자 PowerShell로 서비스를 확인합니다.

```powershell
Get-Service | Where-Object { $_.Name -match 'spice|webdav|WebClient' } | Format-Table Name,Status
Set-Service -Name WebClient -StartupType Automatic; Start-Service WebClient
```

RubraSpice **Settings**에서 *Enable WebDAV folder sharing*과 공유 폴더를 지정하고(게스트가 쓰기를 하려면 *Read-only share* 해제) 다시 접속합니다. 드라이브가 자동으로 보이지 않으면 게스트에서 직접 연결합니다(`localhost`는 게스트 자신).

```cmd
net use Z: http://localhost:9843/ /persistent:no
```

전체 홈 폴더 대신 전용 폴더만 공유하십시오.

## 호스트: 동영상 스트리밍 (`streaming-video=filter`)

QEMU의 SPICE 서버는 기본값(`streaming-video=off`)에서 동영상 스트림을 만들지 않습니다. 재생 중인 영상도 정지 이미지를 연달아 보내는 방식으로 전달되어 무겁고 끊기기 쉽습니다. `filter`로 두면 동영상처럼 빠르게 바뀌는 영역을 찾아 스트림으로 압축합니다. 스트림의 코덱(MJPEG, H.264, VP8, VP9, HEVC)은 아래 *코덱 협상*에서 정해집니다.

이것은 화면 **전송** 최적화이지 게스트의 GPU 가속이 아닙니다. 게스트의 브라우저는 여전히 게스트 CPU로 영상을 디코딩하며, Direct3D 성능이나 60 FPS를 보장하지 않습니다. 손실 압축이라 화질이 떨어질 수 있고, 효과는 화면 내용·CPU·네트워크에 따라 다릅니다.

```bash
EXTRA='-spice streaming-video=filter'
```

QEMU는 보통 여러 `-spice` 옵션을 하나로 합치므로(시작 후 아래 방법으로 확인), 이 인수는 기존 SPICE 포트·비밀번호 설정에 더해집니다. 여기서 포트·주소·비밀번호를 다시 지정하지 마십시오. 기존 추가 인수에 `-spice`나 `streaming-video`가 이미 있으면 붙이지 말고 검토하십시오.

| 값 | 동작 | 용도 |
|---|---|---|
| `off` (기본) | 동영상 스트림 감지 안 함 | 정적 문서, 비교 기준 |
| `filter` | 조건에 맞는 영역만 스트림으로 | 일반 업무, 웹 |
| `all` | 빠르게 바뀌는 영역을 더 넓게 스트림으로 | 동영상 위주 사용 시 시험 |

값을 바꾸려면 덧붙이지 말고 백업으로 되돌린 뒤 새 값을 추가하십시오.

확인:

- 호스트: VM 시작 후 실제 `-spice` 인수를 봅니다. 출력에 비밀번호가 있을 수 있으니 공유하지 마십시오.


```bash
virsh domxml-to-native qemu-argv --domain "$DOMAIN" | tr ' ' '\n' | grep -A1 -- '^-spice$'
```

인수가 들어 있다는 것은 설정이 전달됐다는 뜻일 뿐, 스트림이 실제로 만들어졌다는 증거는 아닙니다.
- RubraSpice: 동영상을 재생하면 로그에 `[Video] Stream started: …`가 찍히고 **Session Info**의 `Video Streams` 줄의 프레임 수가 늘어납니다. 아무 줄도 없으면 호스트에서 스트리밍이 꺼져 있거나(또는 `filter`가 고르기에 영역이 너무 작음) 설정이 적용되지 않은 것입니다.
- 같은 해상도·네트워크에서 적용 전후로 동영상 재생의 끊김·화질·대역폭과 호스트 QEMU CPU 사용률을 비교하고, 나아지지 않으면 되돌리십시오.

### 코덱 협상: H.264 등은 언제 쓰이나

서버가 인코딩하고 RubraSpice가 디코딩합니다. RubraSpice는 접속할 때 이 PC에서 디코딩할 수 있는 코덱을 서버에 알리고(`MULTI_CODEC`), 선호 순서를 보냅니다(`PREFERRED_VIDEO_CODEC_TYPE`).

| 코덱 | RubraSpice 디코더 | 비고 |
|---|---|---|
| MJPEG | Windows WIC | 항상 사용 가능. SPICE 서버 자체 인코더 |
| H.264 | Media Foundation (*Microsoft H264 Video Decoder MFT*) | Windows 기본 내장. 선호 1순위 |
| VP9, VP8 | Media Foundation (*VP9 Video Extensions*) | Microsoft Store 확장(대부분 기본 설치) |
| HEVC | Media Foundation (*HEVC Video Extensions*) | Store 확장이 있을 때만 |

선호 순서는 H.264 > VP9 > VP8 > HEVC > MJPEG이며, 이 PC에 디코더가 없는 코덱은 알리지도 요청하지도 않습니다. 어떤 코덱의 프레임이 세 번 연속 디코딩에 실패하면(성공한 프레임 없이) 그 코덱을 빼고 다음 코덱을 다시 요청합니다.

서버가 H.264·VP8·VP9·HEVC를 보내려면 SPICE 서버(`libspice-server`)가 **GStreamer**와 함께 빌드되어 있고 해당 인코더 플러그인이 설치되어 있어야 합니다. 그렇지 않으면 선호와 관계없이 모든 스트림이 MJPEG입니다. 스트림이 MJPEG여도 정지 이미지 연속보다는 가볍습니다.

#### 서버가 GStreamer를 쓰는지 확인

**RubraSpice 로그로 (가장 확실)**: 스트리밍을 켠 VM에서 동영상을 재생합니다.

| 로그 | 뜻 |
|---|---|
| `[Video] Client decoders: H.264, VP9, VP8, HEVC, MJPEG (…)` | 이 PC가 디코딩할 수 있는 코덱 |
| `[Video] Preferred stream codecs sent: H.264 > VP9 > VP8 > HEVC > MJPEG` | 서버에 보낸 선호 순서 |
| `[Video] Server takes no codec preference (older SPICE server)…` | 오래된 서버: 서버가 코덱을 혼자 고름(보통 MJPEG) |
| `[Video] Stream started: H.264 1280x720` | 스트림 시작과 코덱·크기(바뀔 때만 기록) |
| `[Video] Server encodes H.264: its SPICE server has GStreamer encoders` | 서버가 GStreamer 인코더를 씀 (확정) |
| `[Video] Server sent MJPEG although H.264 was preferred: …` | 서버에 그 코덱의 GStreamer 인코더가 없을 가능성이 큼 (GStreamer 없이 빌드, 플러그인 없음, 또는 `video-codecs` 옵션으로 제한) |
| `[Video] H.264 decoder: Microsoft H264 Video Decoder MFT (Media Foundation)` | 이 PC에서 쓰인 디코더 |
| `[Video] H.264 frames cannot be decoded here; asking the server for VP9 instead` | 디코딩 실패로 코덱을 바꿔 요청함 |

**Session Info**의 `Video:` 줄은 디코더, 처음 요청한 코덱, 서버 판정(`has GStreamer encoders` / `sends MJPEG only (likely no GStreamer encoder)` / `unknown until a video stream starts`)을, `Video Streams:` 줄은 시작된 스트림 수, 마지막 스트림, 코덱별 프레임 수를 보여 줍니다. **Guest Setup** 상태 목록의 *Video streams*도 같은 내용입니다.

**호스트에서 직접**:

```bash
# SPICE 서버 라이브러리가 GStreamer를 링크하는지
ldd "$(ldconfig -p | awk '/libspice-server.so.1 /{print $NF; exit}')" | grep -i gst
# 설치된 인코더 플러그인 (x264·openh264 → H.264, vpx → VP8/VP9)
ls /usr/lib/x86_64-linux-gnu/gstreamer-1.0/ | grep -iE 'x264|openh264|vpx|va|qsv|nvcodec'
```

첫 명령에 `libgst…`가 나오면 GStreamer 지원으로 빌드된 것이고, 둘째 명령에 인코더 플러그인이 있어야 실제로 그 코덱을 보낼 수 있습니다. 서버 쪽 순서를 고정하려면 `-spice` 옵션에 `video-codecs=gstreamer:h264;spice:mjpeg`처럼 지정할 수 있습니다(값에 `;`가 있으므로 TrueNAS `command_line_args`에서의 동작은 확인 후 쓰십시오). TrueNAS는 어플라이언스이므로 패키지를 직접 설치하지 마십시오. 서버에 GStreamer 인코더가 없으면 MJPEG가 최선입니다.

## 되돌리기

VM을 정상 종료한 뒤 백업을 되돌립니다. 백업 이후에 추가한 다른 인수도 함께 사라지므로, 필요하면 현재 값을 먼저 따로 적어 두십시오.

```bash
midclt call vm.update "$VM_ID" "$(jq -ce '{command_line_args}' "$BACKUP")"
midclt call vm.start "$VM_ID"
```

TrueNAS 설정 DB를 직접 고치지 마십시오. VM을 다시 시작하거나 TrueNAS를 업데이트한 뒤에는 실제 인수를 다시 확인하십시오. SPICE·WebDAV 포트는 공용 인터넷에 노출하지 말고, 외부에서는 VPN이나 SSH 터널을 쓰십시오.

## 로그 메시지 해석

| Messages & Log | 의미 |
|---|---|
| `[Playback] The VM has no SPICE sound device` | 호스트에 사운드 장치 없음 → 사운드 장치 추가 |
| `[Record] The VM has no SPICE sound input` | 녹음 코덱 없음 → `hda-duplex` 사용 |
| `[WebDAV] The VM has no org.spice-space.webdav.0 port` | 공유 폴더 포트 없음 → 포트 추가 |
| `[Playback]`/`[Record]`/`[WebDAV]` … `server closed connection before sending SPICE RedLink greeting` | 위와 같은 뜻(채널 목록을 보내지 않는 서버에서) |
| `Failed to connect socket to '/var/run/libvirt/libvirt-sock'` (호스트) | 이 셸에서 `LIBVIRT_DEFAULT_URI`를 지정하지 않음 |
| `[EINVAL] vm_update: Input should be a valid dictionary` (호스트) | 넘긴 JSON이 비어 있음(대개 백업 파일 없음). 아무것도 바뀌지 않았으니 저장값을 다시 조회 |
| `[Video] …` | 위 *코덱 협상* 표 |
| `[vdagent] Disconnected` 뒤 `[vdagent] Connected` | 게스트 에이전트 재시작(로그온, 사용자 전환, 업데이트). 정상이며 클립보드가 다시 켜집니다 |

## 참고 문서

- [TrueNAS SCALE 25.10 — Virtual Machines](https://www.truenas.com/docs/scale/25.10/scaletutorials/virtualmachines/)
- [TrueNAS API v25.10 — `vm.update`](https://api.truenas.com/v25.10/api_methods_vm.update.html)
- [QEMU — Invocation (`-audiodev`)](https://www.qemu.org/docs/master/system/invocation.html)
- [libvirt — Domain XML format](https://www.libvirt.org/formatdomain.html)
- [QEMU SPICE 구현 — `qemu_spice_opts`](https://github.com/qemu/qemu/blob/master/ui/spice-core.c)
- [SPICE 사용자 매뉴얼 — Folder sharing, Host Video Encoding](https://spice.pages.freedesktop.org/spice-space/spice-user-manual.html)
- [spice-webdavd Windows 배포 목록](https://www.spice-space.org/download/windows/spice-webdavd/)
