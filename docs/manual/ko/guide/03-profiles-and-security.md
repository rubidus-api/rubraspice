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

- **인증**: RedLink v2.2와 SPICE 티켓 비밀번호(`RSA-OAEP-SHA1`) 방식을 지원하며, `v0.0.5`에서는 SASL / Kerberos 인증은 지원하지 않습니다.
- **채널 및 에이전트**: Main, Display, Cursor, Inputs 및 SPICE `vdagent`(UTF-8 클립보드 동기화, 선택형 `off`/`ask`/`auto` 다운로드 정책과 MOTW를 포함한 파일 업로드/다운로드, `MONITORS_CONFIG` 해상도 제어)를 구현했습니다. 오디오(Playback/Record), USB 리디렉션, 스마트카드 채널은 이후 단계에서 다룹니다.
- **코덱**: `BITMAP`, `LZ_RGB`, `LZ4`, `QUIC` 소프트웨어 디코더와 Windows WIC JPEG 디코딩을 검증했습니다. Media Foundation(`H.264`/`VP8`/`VP9`) 경로는 `mfplat.dll` / `mfuuid`와 컴파일·링크까지 확인했으며 실시간 비디오 스트림 서버 검증은 아직 남아 있습니다.
