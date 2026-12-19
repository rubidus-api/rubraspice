# 명령줄 실행기

`rubraspice-cli`는 창 없이 SPICE로 VM 하나를 조작합니다. 접속, 키 입력, 글자 입력, 마우스 이동·클릭, 화면 대기, 영역 스크린샷 저장을 할 수 있습니다. 명령마다 JSON 한 줄을 출력하므로 셸 반복문, 테스트, AI 에이전트가 결과를 읽을 수 있습니다. VM이 여러 대라면 VM마다 프로세스를 하나씩 실행합니다.

필요한 것은 뷰어와 같습니다. SPICE 포트와 비밀번호만 있으면 됩니다. 호스트 관리자 권한, `virsh`, QMP는 필요 없습니다.

**현재 상태:** Linux용은 릴리스 페이지에서 `rubraspice-cli-<버전>-linux-x86_64` 실행 파일 하나로 따로 내려받습니다. 설치본이나 압축 파일에 들어 있지 않으며, 내려받은 뒤 `chmod +x`로 실행 권한을 주세요. 소스에서는 `./nob build`가 `build/linux/rubraspice-cli`를 만듭니다. Windows용 `rubraspice-cli.exe`는 이후 릴리스에서 역시 따로 내려받는 파일로 나옵니다. Linux용 파일에는 glibc 2.34 이상(Debian 12, Ubuntu 22.04 이후)만 있으면 됩니다.

## 실행

```sh
export SPICE_PW='...'                        # 스크립트에 쓰지 말고 비밀 저장소에서 가져옵니다
rubraspice-cli --password-env SPICE_PW steps.txt
rubraspice-cli --password-env SPICE_PW --stdin   # 명령을 하나씩
```

| 옵션 | 뜻 |
|---|---|
| `--password-env NAME` | SPICE 비밀번호를 환경 변수 `NAME`에서 읽습니다. 이 옵션이 없으면 터미널에서 묻습니다. |
| `--stdin` | 표준 입력에서 명령을 하나씩 읽습니다. 각 명령의 JSON 줄을 출력한 다음에 다음 명령을 읽습니다. 명령이 실패해도 실행은 끝나지 않습니다. |
| `--config FILE` | `connect <프로필>`에 쓸 프로필이 든 `rubraspice.ini`입니다(기본값 `./rubraspice.ini`). |
| `--keep-going` | 명령이 실패해도 스크립트의 나머지를 실행합니다. |
| `--dry-run` | 접속하지 않고 스크립트만 검사합니다. |

비밀번호는 명령줄 인자나 스크립트 줄로 받지 않습니다. `--stdin` 모드에서도 표준 입력으로 비밀번호를 읽지 않습니다. 실행기는 포트, 파이프 등 외부에서 들어올 수 있는 통로를 열지 않습니다. 표준 입력은 실행기를 시작한 프로세스의 파이프입니다.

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
| `wait-display [timeout=10s]` | 게스트 화면이 나올 때까지 기다립니다. `w`, `h`, `agent`, `abs_mouse`를 알려 줍니다. |
| `sleep <시간>` | 정한 시간만큼 기다리며 세션을 유지합니다. |
| `key <조합>` | 키나 키 조합을 누릅니다. 예: `enter`, `ctrl+alt+del`, `win+r`. 키는 적은 순서대로 눌리고 반대 순서로 떼어집니다. |
| `key-down <키>`, `key-up <키>` | 키를 누른 채로 두거나 뗍니다. |
| `type "<글자>"` | 인쇄 가능한 ASCII를 미국식 자판 배열로 입력합니다. |
| `move X Y`, `click [left\|right\|middle] X Y`, `double-click …`, `drag [버튼] X1 Y1 X2 Y2` | 게스트 픽셀 좌표에서 마우스를 조작합니다. 게스트 에이전트가 필요합니다. |
| `wheel N [X Y]` | 마우스 휠을 N칸 돌립니다. N이 음수이면 위로 올립니다. |
| `shot <파일.png> [X Y W H]` | 화면 전체나 지정한 영역을 PNG 파일로 저장합니다. |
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
- **`type`**은 게스트 자판 배열이 미국식이라고 가정합니다. 다른 배열에서는 일부 글자가 다르게 입력됩니다.
- **Linux 해독:** JPEG 이미지와 동영상 스트림(MJPEG, H.264, VP8, VP9, HEVC)은 시스템에 설치된 FFmpeg 7(`libavcodec.so.61`, `libavutil.so.59`, `libswscale.so.8`)로 해독합니다. Debian과 Ubuntu에서는 `libavcodec61`, `libswscale8` 패키지입니다. 실행기는 접속할 때 이 라이브러리를 불러옵니다. FFmpeg는 실행기에 링크되지도, 함께 배포되지도 않습니다. `connect`가 찾은 결과를 `"decoder"`와 `"streams"`로 알려 줍니다. FFmpeg 7이 없으면 그 영역은 마지막 그림으로 남고, `shot`이 `"stream":"not decoded"`나 `"images_not_decoded":N`으로 알려 줍니다. 어느 경우든 실행기는 서버에 무손실 LZ 이미지를 요청하므로, 멈춰 있는 화면은 정확합니다.
- **모니터:** 실행기는 첫 번째 모니터만 보고 사용합니다.
