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
- 프로필 이름은 제어 문자 및 `[`, `]`, `=`를 허용하지 않으며, 호스트는 공백·제어 문자를 거부하고 포트는 `1..65535`만 허용합니다.
- `rs_profiles_parse`는 사람이 직접 넣은 `password=` 줄을 포함한 알 수 없는 키를 모두 무시하며, `rs_profiles_format`도 절대 다시 쓰지 않습니다.
- 명령줄 인자로는 어떠한 비밀번호나 티켓도 받지 않습니다.

## 전송 및 버퍼 안전장치

- **기본 검증 TLS**: `tls=1`일 때 제공된 CA PEM으로 서버 인증서 체인과 호스트 이름을 검증합니다(`PROVEN_ERR_UNTRUSTED`, `PROVEN_ERR_NAME_MISMATCH` 시 평문 폴백 없이 즉시 실패).
- **명시적 평문 허용**: 프로필에서 **Verify TLS** 체크를 직접 끈 경우에만 평문 TCP 접속을 허용합니다.
- **할당 전 경계 검증**: 모든 RedLink 응답, SPICE 메시지 크기(`max_msg_bytes`), 서피스 크기·스트라이드(`rs_surface_validate`의 `PROVEN_CKD_*` 오버플로 검사), 커서 크기(`1..256`)를 힙 할당 및 복사 이전에 검사합니다.

## 현재 지원 범위 및 제한사항

- **인증**: RedLink v2.2의 SPICE 티켓 비밀번호(`RSA-OAEP-SHA1`)와 `AUTH_SASL`(동적 `secur32.dll` Windows SSPI Kerberos `GSSAPI` — `spice/<host>` SPN·RFC 4752 보안 계층·RFC 4422 SSF 프레이밍, 그리고 검증 TLS 위 RFC 4616 `PLAIN`)을 지원합니다.
- **채널 및 에이전트**: Main, Display(최대 4모니터), Cursor, Inputs, SPICE `vdagent`(UTF-8 클립보드 동기화, 선택형 `off`/`ask`/`auto` 다운로드 정책과 MOTW를 포함한 파일 업로드/다운로드, HiDPI 동기화, `MONITORS_CONFIG` 해상도 제어), 오디오(`Playback` / `Record`), WebDAV 공유 폴더(`spice-webdavd`), 스마트카드(`winscard.dll`), USB 리디렉션(`usbredir` 1.x + 동적 `UsbDkHelper.dll`)을 구현했습니다.
- **경로 및 실행 격리**: WebDAV 파일 접근은 경로를 정규화하고 심볼릭 링크·재분석 지점(`FILE_FLAG_OPEN_REPARSE_POINT`) 탈출을 차단해 지정 `shared_dir` 안에만 머뭅니다. `d3d11.dll`, `d3dcompiler_47.dll`, `secur32.dll`, `mfplat.dll`, `winscard.dll`, `UsbDkHelper.dll`은 시스템 경로(`LOAD_LIBRARY_SEARCH_SYSTEM32` 및 `%ProgramFiles%\UsbDk Runtime Library\`)로만 동적 로드해 12개 표준 Windows OS 정적 임포트 DLL 구성을 유지하며, `daynix/UsbDk`(Apache-2.0)는 사용자 확인 없이 자동 설치하지 않습니다.
- **코덱**: `BITMAP`, `LZ_RGB`, `GLZ`, `LZ4`, `QUIC` 소프트웨어 디코더와 Windows WIC JPEG 디코딩, Windows 11 `MSOpusDecoder` 오디오 MFT를 확인했습니다. Media Foundation(`H.264`/`VP8`/`VP9`) 비디오 디코딩은 `mfplat.dll` / `mfuuid`와 컴파일·링크까지 확인했으며 실시간 비디오 스트림 서버 검증이 남아 있습니다.
