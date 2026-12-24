# 명령줄 실행기

`rubraspice-cli`는 창 없이 SPICE로 VM 하나를 조작합니다. 접속, 키 입력, 글자 입력, 마우스 이동·클릭, 화면 대기, 영역 스크린샷 저장을 할 수 있습니다. 명령마다 JSON 한 줄을 출력하므로 셸 반복문, 테스트, AI 에이전트가 결과를 읽을 수 있습니다. VM이 여러 대라면 VM마다 프로세스를 하나씩 실행합니다.

필요한 것은 뷰어와 같습니다. SPICE 포트와 비밀번호만 있으면 됩니다. 호스트 관리자 권한, `virsh`, QMP는 필요 없습니다.

**내려받기:** 릴리스 페이지마다 실행기가 실행 파일 하나로 따로 있습니다. 설치본이나 압축 파일에 들어 있지 않습니다. Windows 10(1903 이후)과 11용은 `rubraspice-cli-<버전>-win-x64.exe`이고, Linux용은 `rubraspice-cli-<버전>-linux-x86_64`입니다. Linux에서는 내려받은 뒤 `chmod +x`로 실행 권한을 주세요. glibc 2.34 이상(Debian 12, Ubuntu 22.04 이후)만 있으면 됩니다. 소스에서는 `./nob build -target windows`와 `./nob build`가 `build/` 아래에 만듭니다. 명령은 양쪽이 같습니다.

## 실행

```sh
rubraspice-cli --password-file ~/.config/vm-pw steps.txt   # 본인만 읽을 수 있는 파일(chmod 600)
rubraspice-cli --password-file ~/.config/vm-pw --stdin     # 명령을 하나씩
```

| 옵션 | 뜻 |
|---|---|
| `--password-file FILE` | SPICE 비밀번호를 `FILE`의 첫 줄에서 읽습니다. 다른 사용자가 읽을 수 있는 파일이면 경고합니다. |
| `--password-fd N` | 열려 있는 파일 디스크립터 `N`의 첫 줄에서 읽습니다. 호출하는 프로그램이 만든 파이프 등에 씁니다. |
| `--password-env NAME` | 환경 변수 `NAME`에서 읽습니다. 같은 사용자의 다른 프로그램이 환경 변수를 볼 수 있으므로 파일이나 디스크립터를 권합니다. |
| `--stdin` | 표준 입력에서 명령을 하나씩 읽습니다. 각 명령의 JSON 줄을 출력한 다음에 다음 명령을 읽습니다. 명령이 실패해도 실행은 끝나지 않습니다. |
| `--config FILE` | `connect <프로필>`에 쓸 프로필이 든 `rubraspice.ini`입니다(기본값 `./rubraspice.ini`). |
| `--keep-going` | 명령이 실패해도 스크립트의 나머지를 실행합니다. |
| `--dry-run` | 접속하지 않고 스크립트만 검사합니다. |

비밀번호 옵션은 셋 중 하나만 줄 수 있습니다. 하나도 없으면 터미널에서 묻습니다. 비밀번호는 명령줄 인자나 스크립트 줄로 받지 않습니다. `--stdin` 모드에서도 표준 입력으로 비밀번호를 읽지 않습니다. 실행기는 포트, 파이프 등 외부에서 들어올 수 있는 통로를 열지 않습니다. 표준 입력은 실행기를 시작한 프로세스의 파이프입니다.

**종료 코드:**
- `0`: 모든 명령 성공.
- `1`: 명령 실패. `--keep-going`이 없으면 스크립트는 첫 실패에서 멈춥니다.
- `2`: 사용법 오류.
- `3`: 접속 또는 비밀번호 실패.

## 명령

한 줄에 명령 하나씩 씁니다. `#`부터는 주석이고, 따옴표 안 글자에서는 `\"`와 `\\`를 씁니다. 좌표는 게스트 픽셀 기준입니다. 시간에는 `500ms`, `2s`, `1m`처럼 단위를 붙이며, 숫자만 쓰면 밀리초입니다.

| 명령 | 동작 |
|---|---|
| `connect <프로필>` | `rubraspice.ini`의 프로필로 접속합니다. VPN 터널을 쓰는 프로필은 거부합니다. 실행기에는 아직 터널이 없고, 직접 접속으로 대신하지도 않습니다. |
| `connect <호스트> <포트> [tls\|plain] [ca=<pem>]` | 호스트와 포트로 접속합니다. 기본값은 `tls`입니다. |
| `connect ws://<호스트>[:포트][/경로]`, `connect wss://… [ca=<pem>]` | `websockify`나 웹 콘솔이 제공하는 WebSocket으로 접속합니다(바이너리 메시지, 하위 프로토콜 `binary`). `wss`는 서버 인증서를 확인합니다. 사용자 이름이나 비밀번호가 든 URL은 거부합니다. |
| `status` | `connected`, `up`, `w`, `h`, `agent`, `abs_mouse`, `streams`(현재 동영상 스트림 수), `sound`를 알려 줍니다. 언제든 쓸 수 있습니다. 세션이 끊겼으면 `up`이 `false`이고 `reason`에 이유가 나옵니다. 이때 `connect`로 새로 접속할 수 있습니다. |
| `wait-display [timeout=10s]` | 게스트 화면이 나올 때까지 기다립니다. `w`, `h`, `agent`, `abs_mouse`를 알려 줍니다. |
| `sleep <시간>` | 정한 시간만큼 기다리며 세션을 유지합니다. |
| `key <조합>` | 키나 키 조합을 누릅니다. 예: `enter`, `ctrl+alt+del`, `win+r`. 키는 적은 순서대로 눌리고 반대 순서로 떼어집니다. |
| `key-down <키>`, `key-up <키>` | 키를 누른 채로 두거나 뗍니다. |
| `type "<글자>"` | 인쇄 가능한 ASCII를 미국식 자판 배열로 입력합니다. |
| `clip-set "<글자>"` | 게스트 클립보드에 유니코드 글자를 넣습니다(UTF-8로 1023바이트까지). 이어서 `key ctrl+v`로 붙여 넣습니다. 한글처럼 ASCII가 아닌 글자는 이렇게 입력합니다. |
| `clip-get [timeout=10s]` | 마지막 `clip-get`이나 `clip-set` 이후 게스트가 복사한 글자를 `text`로 알려 줍니다. 복사한 것이 없으면 기다립니다. |
| `upload <파일> [timeout=10s]` | 게스트 에이전트를 통해 파일을 보냅니다. 저장 폴더는 에이전트가 정합니다(Windows는 바탕 화면). 제한 시간은 전송이 멈춰 있는 동안만 셉니다. |
| `audio-stat` | 게스트가 소리를 재생 중인지와 `rate`, `channels`, `packets`, `frames`, `muted`, `volume`(퍼센트)을 알려 줍니다. |
| `audio-wav <파일.wav> <시간>` | 게스트가 재생하는 소리를 그 길이의 16비트 WAV 파일로 녹음합니다. 재생이 없는 구간은 무음입니다. `frames_played`와 `peak`(0~32768, 0이면 무음)를 알려 줍니다. 게스트의 볼륨 설정은 적용하지 않습니다. |
| `move X Y`, `click [left\|right\|middle] X Y`, `double-click …`, `drag [버튼] X1 Y1 X2 Y2` | 게스트 픽셀 좌표에서 마우스를 조작합니다. 게스트 에이전트가 필요합니다. |
| `wheel N [X Y]` | 마우스 휠을 N칸 돌립니다. N이 음수이면 위로 올립니다. |
| `shot <파일.png> [X Y W H]` | 화면 전체나 지정한 영역을 PNG 파일로 저장합니다. |
| `record-start <파일.mp4> [X Y W H] [fps=N]` | 화면 전체나 지정한 영역을 게스트 소리와 함께 녹화하기 시작합니다. `fps`는 1~30이고 기본값은 15입니다. `codec`과 소리 유무(`sound`)를 알려 줍니다. 녹화 중에도 다른 명령을 쓸 수 있습니다. |
| `record-stop [timeout=60s]` | 녹화를 끝내고 파일이 완성될 때까지 기다립니다. `frames`, `duration_ms`, `late`를 알려 줍니다. `late`는 인코더나 실행기가 늦어 앞 그림을 되풀이한 횟수입니다. `disconnect`나 스크립트의 끝도 녹화를 끝냅니다. |
| `wait-change [X Y W H] [timeout=10s]` | 영역이 명령을 시작한 때와 달라질 때까지 기다립니다. |
| `wait-still [X Y W H] <시간> [timeout=10s]` | 영역이 정한 시간 동안 바뀌지 않을 때까지 기다립니다. |
| `wait-pixel X Y #rrggbb [tol=N] [timeout=10s]` | 픽셀이 그 색이 될 때까지 기다립니다. 채널마다 `N`만큼의 차이는 허용합니다. |
| `resolution W H` | 게스트 에이전트에 W × H 모니터 하나를 요청하고, 화면이 그 크기가 될 때까지 기다립니다. |
| `print "<글자>"` | 출력에 표시 줄을 남깁니다. |
| `disconnect` | 세션을 닫습니다. |

JSON 줄은 `{"line":7,"cmd":"shot","file":"after.png","x":0,"y":0,"w":1366,"h":768,"ok":true,"ms":41}` 같은 모양입니다. 실패하면 `"error":"…"`가 붙고, 같은 메시지가 표준 오류에도 나옵니다.

## 예

```text
# 메모장을 열고 글자를 입력
connect workstation
wait-display
key win+r
wait-still 500ms timeout=5s
type "notepad"
key enter
wait-change timeout=10s
wait-still 1s timeout=10s
type "hello from the runner"
shot notepad.png
```

## 제한

- **마우스 좌표**에는 게스트 에이전트(spice-vdagent)가 필요합니다. 에이전트가 있으면 SPICE가 클라이언트 마우스 모드로 동작해 좌표가 정확합니다. 에이전트가 없으면 실행기는 위치를 추측하지 않고 오류를 알립니다.
- **클립보드와 파일 전송**에는 게스트 에이전트와 로그인된 게스트 바탕 화면이 필요합니다. 게스트는 붙여 넣는 순간에 글자를 가져가므로, `key ctrl+v` 뒤에 `wait-still` 등으로 세션을 잠시 유지하세요.
- **소리**에는 VM의 SPICE 사운드 장치가 필요합니다. 장치가 없으면 `audio-stat`과 `audio-wav`가 실패하고 그 이유를 알려 줍니다. 나머지 기능은 그대로 동작합니다.
- **녹화** 파일은 H.264 영상과 AAC 소리가 든 MP4입니다. Linux에서는 `ffmpeg` 프로그램이 필요합니다(Debian, Ubuntu: `apt install ffmpeg`). 그 프로그램에 H.264 인코더가 없으면 영상은 MPEG-4 Part 2가 되며, 일부 재생기에서는 열리지 않습니다. Windows에서는 따로 설치할 것이 없습니다. 단, N 에디션에는 미디어 기능 팩이 필요합니다.
- **녹화 크기**는 시작할 때 정해집니다. 너비나 높이가 홀수이면 1픽셀을 줄입니다. 게스트가 해상도를 바꾸면 녹화는 거기서 끝나고 `record-stop`이 오류로 알려 줍니다. 그때까지의 파일은 정상입니다. 녹화 중에 실행기를 강제로 종료하면 재생되지 않는 파일이 남습니다.
- **사운드 장치가 없는 VM**은 소리 없이 녹화합니다. 게스트의 볼륨 설정은 적용하지 않습니다.
- **유휴 세션**은 유지됩니다. 다음 명령을 기다리는 동안에도 실행기가 서버에 응답하고 연결을 살려 둡니다.
- **`type`**은 게스트 자판 배열이 미국식이라고 가정합니다. 다른 배열에서는 일부 글자가 다르게 입력됩니다.
- **Windows:** JPEG 이미지와 동영상 스트림은 Windows에 들어 있는 해독기로 풀므로 따로 설치할 것이 없습니다. 파일 이름과 스크립트의 글자는 UTF-8입니다. PowerShell이나 다른 프로그램에서 `--stdin`으로 명령을 보낼 때도 UTF-8로 보내세요. 비밀번호 파일의 접근 권한은 확인하지 않습니다.
- **Linux 해독:** JPEG 이미지와 동영상 스트림(MJPEG, H.264, VP8, VP9, HEVC)은 시스템에 설치된 FFmpeg 7(`libavcodec.so.61`, `libavutil.so.59`, `libswscale.so.8`)로 해독합니다. Debian과 Ubuntu에서는 `libavcodec61`, `libswscale8` 패키지입니다. 실행기는 접속할 때 이 라이브러리를 불러옵니다. FFmpeg는 실행기에 링크되지도, 함께 배포되지도 않습니다. `connect`가 찾은 결과를 `"decoder"`와 `"streams"`로 알려 줍니다. FFmpeg 7이 없으면 그 영역은 마지막 그림으로 남고, `shot`이 `"stream":"not decoded"`나 `"images_not_decoded":N`으로 알려 줍니다. 어느 경우든 실행기는 서버에 무손실 LZ 이미지를 요청하므로, 멈춰 있는 화면은 정확합니다.
- **모니터:** 실행기는 첫 번째 모니터만 보고 사용합니다.
