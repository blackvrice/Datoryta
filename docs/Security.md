# 보안과 안정성

데이터베이스 파일, WAL, 백업, 백업 패키지, CLI 입력(export 파일, 값 파일)은 모두 **신뢰하지 않는 입력**으로 다룹니다.

## 방어 항목

| 위협 | 방어 | 시험 |
|---|---|---|
| 정수 넘침 | 오프셋과 크기 계산에 `mulOverflows` / `addOverflows`, u64 크기 | 단위, fuzz |
| 버퍼 넘침, 범위 밖 접근 | 노드 파싱이 모든 셀 오프셋과 길이를 페이지 안으로 제한, 헤더와 WAL 기록 길이 검사 | `NodeView` fuzz, 손상 파일 fuzz |
| 잘못된 파일 오프셋, 잘못된 페이지 ID | 모든 참조는 `0 < id < pageCount`, 페이지 헤더의 ID 일치 검사 | 손상 시험 |
| 손상된 페이지 | CRC-32C, 종류와 버전 검사 → `ChecksumMismatch` / `Corrupted` (잘못된 값을 돌려주지 않음) | fault, fuzz |
| 손상된 인덱스 | 키 순서, 깊이, owner, 형제 연결, 레코드 수 검사(`verify`) | 속성, fuzz |
| 비정상 데이터 크기 | 헤더의 크기를 믿고 할당하지 않음. 값 원본 크기, WAL 크기, 매니페스트 크기를 한도와 먼저 비교 | 단위 |
| 고갈 공격 | `DatabaseLimits`(아래), `maxScanResults`, `maxWalSize` | fault |
| 무한 순회, 순환 페이지 참조 | `maxTraversalDepth`, 순회 시 키 엄격 증가 검사, Overflow 사슬 길이 고정, 검증 시 방문 페이지 수 ≤ pageCount, Free List 순환 감지 | fuzz |
| 압축 폭탄 | 원본 크기 선검사 + 출력 크기 일치 | 단위 |
| 디스크 공간 부족, 부분 쓰기 | `DiskFull`, WAL 기록 단위 CRC, 잘린 기록 폐기 | fault, crash |
| 데이터 경쟁 | 내부 뮤텍스와 Gate, 불변 페이지 버퍼 | 동시성 시험, TSan(Partial) |
| 트랜잭션 실패 | Failed 상태 → 부분 변경 커밋 불가 | 통합, fault |
| 잘못된 백업 파일 | 복원 전 검증, 패키지 SHA-256, 매니페스트 필드 검사 | 백업 시험 |
| 파일 포맷 충돌 | 매직, 버전, 필수 기능, WAL의 databaseId 일치 | 단위, fault |
| 경로 | 백업, 복원, CLI의 출력 파일은 기존 파일을 덮어쓰지 않음(명시적 `overwrite` / `--force` 필요), 같은 파일 거부, 패키지 추출은 Archivoryta의 안전한 추출 | 백업, CLI 시험 |

## DatabaseLimits (기본값)

| 한도 | 기본 | 의미 |
|---|---|---|
| maxDatabaseSize | 1 TiB | 페이지 수 × 페이지 크기 |
| maxKeySize | 1024 | 페이지 크기 상한과 작은 쪽(4 KiB: 992) |
| maxValueSize | 256 MiB | 원본 값 |
| maxCollectionCount | 4096 | |
| maxCacheSize | 4 GiB | `cacheSize` 상한 |
| maxBatchSize | 1,000,000 | `putBatch` / `eraseBatch` 항목 수 |
| maxTransactionSize | 1 GiB | 쓰기 트랜잭션이 바꾼 페이지 바이트(메모리에 머묾) |
| maxCompressionOutputSize | 256 MiB | 압축 해제 출력 |
| maxTraversalDepth | 64 | B+ Tree 높이 |
| maxWalSize | 4 GiB | 복구가 읽는 WAL 크기 |
| maxScanResults | 10,000,000 | `scan` 한 번의 결과 수 |

한도는 파일에 저장하지 않고 열 때 정합니다. 신뢰하지 않는 파일은 더 엄격한 한도로 열 수 있습니다.

## Fuzz

- `fuzz_smoke`(항상 실행): 정상 데이터베이스 파일 250개를 무작위로 변형해 열기, 검증, 전체 순회를 시도합니다. WAL 파일 200개도
  변형해 복구를 시도합니다. 충돌이나 무한 루프 없이 끝나야 합니다. 반환된 데이터가 원본과 같은지는 이 시험이 확인하지 않습니다.
- `NodeView::parse` 단위 fuzz(무작위 페이지 바이트)
- libFuzzer 대상(`tests/fuzz/fuzz_open.cpp`, Clang, `DATORYTA_BUILD_FUZZERS=ON`)은 짧게 실행해 충돌이 없었습니다(**Partial**, [PlatformSupport.md](PlatformSupport.md)).
- Record·WAL 파서는 위의 파일 변형 시험이 덮습니다. 파서별 libFuzzer 장시간 실행은 Unverified입니다.

## Sanitizer

| 도구 | 상태 |
|---|---|
| ASan (MSVC, Clang) · UBSan (Clang) | **Verified**: 전체 시험 통과 |
| TSan (Clang) | **Partial**: 동시성 시험에서 경쟁 보고 없음 |

## 암호화와 인증

- 암호화는 **직접 구현하지 않습니다**. 저장 데이터, 백업, 네트워크 암호화는 향후 Cryptoryta와 연동합니다.
- **CRC-32C와 SHA-256은 손상 감지용**입니다. 공격자는 파일을 고치고 체크섬을 다시 계산할 수 있으므로, 인증이나 전자서명으로
  보지 않습니다.
- 경계 설계: 암호화는 `StorageBackend`(페이지 단위, 예: EncryptedStorage) 또는 값 codec 계층에 들어갈 자리가 있습니다.
  키 관리는 애플리케이션 또는 Cryptoryta의 책임으로 두고, 파일 헤더에는 required feature 비트로 표시할 계획입니다. 0.1.0에는
  이와 관련한 공개 API가 없습니다.
