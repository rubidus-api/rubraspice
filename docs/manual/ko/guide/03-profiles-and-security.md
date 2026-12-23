# 프로필과 보안

RubraSpice는 재사용 가능한 접속 설정과 휘발성 인증 비밀을 엄격히 분리합니다.

## 저장 프로필 형식

접속 프로필은 실행 중인 실행 파일과 같은 폴더의 `rubraspice.ini`에 저장됩니다:

```ini
[office-vm]
host=spice.example.internal
port=5900
tls=1
ca_path=C:\certs\spice-ca.pem
```

- 최대 `32`개 프로필(`RS_MAX_PROFILES`)을 저장할 수 있습니다.
- **Duplicate**는 고른 저장 연결을 `<이름> (copy)`(이미 있으면 `(copy 2)` 등)라는 새 초안으로 복사합니다. 호스트, 포트, TLS, CA 파일, 암호화된 터널 설정이 저장된 그대로 복사됩니다. 이름을 바꾸고 **Save Profile**을 누르면 저장되며, 그 전에는 파일에 아무것도 쓰지 않습니다.
- 프로필 이름은 제어 문자 및 `[`, `]`, `=`를 허용하지 않으며, 호스트는 공백·제어 문자를 거부하고 포트는 `1..65535`만 허용합니다.
- **`.ini`를 손으로 고칠 때**: 저장은 앱에서 바꾼 것만 고칩니다. 나머지 줄은 쓴 그대로 남습니다(주석, 빈 줄, 띄어쓰기, 순서, 줄 끝 형식, 이 버전이 모르는 키, 읽을 수 없는 줄). 바뀐 값은 그 값의 줄에 쓰고, 새 키는 그 섹션의 마지막 키 다음에, 새 프로필은 파일 끝에 넣으며, 프로필을 지우면 그 섹션이 빠집니다. **▲**나 **▼**로 옮기면 바로 위 주석 줄을 포함해 섹션이 통째로 옮겨집니다.
- 사람이 직접 넣은 `password=` 줄(`passwd`, `pass`, `pwd`, `ticket`, `secret`, `token`도)은 무시합니다. RubraSpice는 파일에서 비밀번호를 읽지도 쓰지도 않습니다. 앱이 관리하지 않는 다른 줄처럼 쓴 그대로 남으니, 원치 않으면 직접 지우세요.
- **버전 사이에 `.ini` 옮기기**: 이 버전이 읽을 수 없는 프로필 섹션(새 버전이 썼거나 손상됨)은 그대로 남고 Saved Connections에 회색으로 보입니다. 그 줄의 ✕로 지울 수 있고, 새 프로필은 그 이름을 쓸 수 없습니다. 파일 전체를 읽을 수 없으면(1 MiB 초과, 읽기 실패, 텍스트가 아님) 시작할 때 알려 주고, 파일을 고치거나 옮길 때까지 아무것도 저장하지 않습니다.
- 저장에 실패하면(예: 파일이 읽기 전용) 메시지 창으로 알려 줍니다.
- 명령줄 인자로는 어떠한 비밀번호나 티켓도 받지 않습니다.

## 전송 및 버퍼 안전장치

- **기본 검증 TLS**: `tls=1`일 때 제공된 CA PEM으로 서버 인증서 체인과 호스트 이름을 검증합니다(`PROVEN_ERR_UNTRUSTED`, `PROVEN_ERR_NAME_MISMATCH` 시 평문 폴백 없이 즉시 실패).
- **명시적 평문 허용**: 프로필에서 **Verify TLS** 체크를 직접 끈 경우에만 평문 TCP 접속을 허용합니다.
- **할당 전 경계 검증**: 모든 RedLink 응답, SPICE 메시지 크기(`max_msg_bytes`), 서피스 크기·스트라이드(`rs_surface_validate`의 `PROVEN_CKD_*` 오버플로 검사), 커서 크기(`1..256`)를 힙 할당 및 복사 이전에 검사합니다.

## WireGuard 터널

프로필은 RubraSpice에 내장된 WireGuard 클라이언트를 거쳐 SPICE 서버에 접속할 수 있습니다. 예를 들어 집 공유기의 WireGuard 뒤에 있는 VM에 접속할 때 씁니다. 터널로 나가는 것은 그 프로필의 SPICE 연결뿐입니다. RubraSpice는 네트워크 어댑터나 경로를 설치하지 않고, 수신 포트를 열지 않으며, 관리자 권한이 필요 없습니다. PC의 다른 프로그램은 이 터널을 쓸 수 없습니다.

1. 공유기(또는 다른 WireGuard 서버)에서 클라이언트 설정을 받습니다. 흔히 쓰는 `wg-quick` 형식의 `.conf` 파일이며, `[Peer]`가 하나여야 합니다.
2. **Connections**에서 프로필을 고르거나 새로 만들고, **Tunnel** 줄의 **Import .conf...**를 눌러 파일을 고릅니다. RubraSpice가 파일을 검사한 뒤 암호를 두 번 묻고, 설정을 그 암호로 암호화해 저장합니다. 그러면 그 줄에 피어, 터널 주소, 사전 공유 키 설정 여부가 표시됩니다. 키는 표시되지 않습니다. 나중에는 그 줄에 `password-protected`만 표시됩니다. 자세한 내용은 접속할 때까지 암호화된 채로 있습니다.
3. **Host**에 터널 안쪽 SPICE 서버의 IPv4 주소나 이름을 넣고 **Save Profile**을 누릅니다. 주소는 `.conf`의 `AllowedIPs` 안에 있어야 합니다. 이름은 `.conf`의 `DNS =` 서버에만 터널 안에서 묻고(TCP, 포트 53), PC의 일반 DNS로는 묻지 않습니다. `DNS =`의 검색 도메인은 쓰지 않으므로 전체 이름(`vm1.example.lan`)을 넣으세요. **Verify TLS**는 **Host**에 입력한 그대로와 인증서를 비교합니다.
4. **Connect**를 누르면 **SPICE Authentication** 창에서 **Tunnel password**도 묻습니다. RubraSpice는 그 암호로 설정을 열고, WireGuard 핸드셰이크를 마친 뒤(최대 15초) 그 위로 SPICE 채널을 엽니다. 터널 안에서도 **Verify TLS**는 그대로 적용됩니다.

- **저장**: `.conf`는 내 암호로 암호화된 형태로만 `rubraspice.ini`에 저장됩니다(`wg_conf_sealed=`). 그래서 `.ini`를 다른 PC나 다른 Windows 사용자에게 복사해 같은 암호로 쓸 수 있습니다. 저장값에는 쓴 알고리즘 이름이 들어 있습니다. 예: `$rswg1$argon2id$v=19,m=65536,t=10,p=1$xchacha20-poly1305$...`. 키는 암호에서 Argon2id(64 MiB, 10회)로 만들고, 설정은 XChaCha20-Poly1305로 암호화합니다. 나중 버전은 알고리즘을 추가해도 이 형식을 계속 읽습니다. 더 새 버전이 이 버전이 모르는 알고리즘으로 쓴 값은 그 이름을 보여 주며 거부합니다.
- **암호**: 접속할 때마다 묻고, 저장하지 않습니다. 설정을 연 즉시 지웁니다. 암호는 반드시 있어야 합니다(1~256바이트). 최소 길이는 없지만 `.ini`를 손에 넣은 사람은 오프라인에서 암호를 계속 시도할 수 있으니 길게 쓰세요. 암호를 바꾸려면 프로필을 고르고 Tunnel 줄의 **Change password...**를 눌러 현재 암호와 새 암호(두 번)를 입력한 뒤 **Save Profile**을 누르세요(다른 곳에 복사해 둔 `.ini`는 이전 암호 그대로입니다). 잊은 암호는 되찾을 수 없습니다. `.conf`를 다시 가져오세요.
- **호스트 설정 키**: 호스트를 설정하는 키(`PostUp`, `ListenPort`, `Table` 등)는 버리고 실행하지 않습니다. IPv6 항목은 건너뜁니다.
- **직접 연결로 넘어가지 않음**: 암호가 틀렸거나(`Wrong tunnel password (or damaged settings)`), **Host**가 `AllowedIPs` 밖이거나, 핸드셰이크에 응답이 없으면 프로필은 아예 접속하지 않습니다.
- **Keepalive**: 접속해 있는 동안 25초마다(`.conf`에 `PersistentKeepalive`가 있으면 그 간격으로) 작은 keepalive를 보내므로, 한동안 조용했어도 NAT 너머의 서버가 계속 화면을 보낼 수 있습니다.
- **보안**: 공유기는 `.conf`에 있는 공개 키로 인증됩니다(WireGuard의 Noise 핸드셰이크). 중간에 있는 사람은 연결을 막을 수는 있어도 내용을 읽거나 바꿀 수는 없습니다. **Remove tunnel**을 누르고 **Save Profile**을 누르면 암호화된 설정이 지워집니다.
- **로그와 Session Info**: `[Tunnel]` 줄에 핸드셰이크(왕복 시간), 2분마다의 세션 갱신, 실패가 기록됩니다. Session Info의 **Tunnel** 줄은 터널 주소, 핸드셰이크 수, 패킷 수, 버린 패킷 수를 보여 줍니다. 어느 쪽에도 키나 엔드포인트는 나오지 않습니다.
- **상표**: "WireGuard" and the "WireGuard" logo are registered trademarks of Jason A. Donenfeld. ("WireGuard"와 "WireGuard" 로고는 Jason A. Donenfeld의 등록 상표입니다.) RubraSpice의 터널은 공개된 프로토콜 설명을 보고 따로 구현한 것으로, WireGuard 프로젝트([wireguard.com](https://www.wireguard.com/))가 만들거나 보증하거나 관련된 것이 아닙니다.

## 현재 지원 범위 및 제한사항

- **인증**: RedLink v2.2의 SPICE 티켓 비밀번호(`RSA-OAEP-SHA1`)와 `AUTH_SASL`(동적 `secur32.dll` Windows SSPI Kerberos `GSSAPI` — `spice/<host>` SPN·RFC 4752 보안 계층·RFC 4422 SSF 프레이밍, 그리고 검증 TLS 위 RFC 4616 `PLAIN`)을 지원합니다.
- **채널 및 에이전트**: Main, Display(최대 4모니터), Cursor, Inputs, SPICE `vdagent`(UTF-8 클립보드 동기화, 선택형 `off`/`ask`/`auto` 다운로드 정책과 MOTW를 포함한 파일 업로드/다운로드, HiDPI 동기화, `MONITORS_CONFIG` 해상도 제어), 오디오(`Playback` / `Record`), WebDAV 공유 폴더(`spice-webdavd`), 스마트카드(`winscard.dll`), USB 리디렉션(`usbredir` 1.x + 동적 `UsbDkHelper.dll`)을 구현했습니다.
- **경로 및 실행 격리**: WebDAV 파일 접근은 경로를 정규화하고 심볼릭 링크·재분석 지점(`FILE_FLAG_OPEN_REPARSE_POINT`) 탈출을 차단해 지정 `shared_dir` 안에만 머뭅니다. `d3d11.dll`, `d3dcompiler_47.dll`, `secur32.dll`, `mfplat.dll`, `winscard.dll`, `UsbDkHelper.dll`은 시스템 경로(`LOAD_LIBRARY_SEARCH_SYSTEM32` 및 `%ProgramFiles%\UsbDk Runtime Library\`)로만 동적 로드해 12개 표준 Windows OS 정적 임포트 DLL 구성을 유지하며, `daynix/UsbDk`(Apache-2.0)는 사용자 확인 없이 자동 설치하지 않습니다.
- **코덱**: `BITMAP`, `LZ_RGB`, `GLZ`, `LZ4`, `QUIC` 소프트웨어 디코더와 Windows WIC JPEG 디코딩, Windows 11 `MSOpusDecoder` 오디오 MFT를 확인했습니다. Media Foundation(`H.264`/`VP8`/`VP9`) 비디오 디코딩은 `mfplat.dll` / `mfuuid`와 컴파일·링크까지 확인했으며 실시간 비디오 스트림 서버 검증이 남아 있습니다.
