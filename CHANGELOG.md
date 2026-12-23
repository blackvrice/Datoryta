# Changelog

형식: [Keep a Changelog](https://keepachangelog.com/) · 버전: [SemVer](docs/Versioning.md)

## [0.1.0] — Storage Foundation (미배포: 릴리스 차단 요소는 아래)

### Added

- 자체 페이지 저장 엔진: `FileStorage`, `MemoryStorage`, 페이지 4~64 KiB, CRC-32C, 빈 페이지 재사용, Overflow 페이지
- 파일 포맷 1: 명시적 리틀 엔디언, 버전·Feature Flag 검사 ([docs/FileFormat.md](docs/FileFormat.md))
- LRU 버퍼 풀, B+ Tree 기본 인덱스(분할, 병합, 범위·접두사·역방향 순회, 검증)
- 컬렉션(생성, 이름 변경, 삭제가 트랜잭션), Insert/Update/Upsert, 배치, 커서, 필터, 정수 키 인코딩
- 단일 쓰기 · 다중 읽기 트랜잭션, RAII rollback, WAL, 체크포인트, 비정상 종료 복구
- 값 압축(LZ4, Zstandard), 백업·복원, `.tar.zst` 백업 패키지, 무결성 검사, 통계
- C ABI(`daty_`), CLI, 정적·공유 바이너리 패키지

### Fixed (개발 중 발견)

- B+ Tree: 크기 때문에 합칠 수 없는 형제를 재분배할 때 오른쪽 노드의 키를 잃어 `Corrupted`가 되던 결함. 1M 벤치마크에서 발견했고
  회귀 시험을 추가했습니다. 잘못된 노드는 이제 쓰기 전에 거부합니다
- `backup --force`가 새 백업을 검증하기 전에 이전 백업을 지우던 순서. 이제 검증을 통과해야 바꿉니다
- 복원이 마지막 단계에서 실패하면 기존 파일을 원래 이름으로 되돌립니다

### 알려진 한계

- 데이터가 버퍼 풀보다 크면 동시 읽기가 단일 스레드보다 느릴 수 있습니다 ([docs/Performance.md](docs/Performance.md))
- 커밋은 진행 중인 읽기 트랜잭션이 끝나기를 기다립니다
- 파일은 줄어들지 않습니다(Compact / Vacuum 없음). 암호화가 없습니다

### 릴리스 차단 요소

1. `datoryta.lock.json`의 의존 SDK URL이 개발 PC의 `file://` 경로입니다. 다른 PC에서는 `PACKAGE` 모드로 빌드할 수 없습니다
2. CI를 한 번도 실행하지 않았습니다

### Unverified

전원 차단과 OS 크래시, xfs·APFS 위의 동기화, 메모리 할당 실패 주입, macOS, ARM64. 자세한 내용은
[docs/PlatformSupport.md](docs/PlatformSupport.md).
