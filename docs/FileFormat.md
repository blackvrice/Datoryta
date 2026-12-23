# 데이터베이스 파일 포맷 (포맷 버전 1)

상태: **Implemented · Verified** (Windows x64). 0.x 동안 바뀔 수 있습니다. 변경 정책은 [Versioning.md](Versioning.md),
이전 버전 처리는 [Migration.md](Migration.md)에 있습니다.

## 1. 파일

| 파일 | 내용 |
|---|---|
| `<name>.daty` | 데이터베이스 파일: 고정 크기 페이지의 배열. 페이지 0은 파일 헤더 |
| `<name>.daty-wal` | Write-Ahead Log ([WAL.md](WAL.md)). 데이터베이스 파일과 한 쌍이며, 따로 복사하거나 지우면 안 됨 |
| `<name>.daty-wal.discarded-<n>` | 복구가 버린 WAL 원본을 보존한 파일 (`preserveDiscardedWal`) |

확장자 `.daty`는 형제 SDK들의 확장자(`.axtl`, `.srvx`, `.tar.zst` 등)와 겹치지 않습니다. 라이브러리가 확장자를 강제하지는 않고,
포맷은 매직 넘버로 감지합니다.

규칙:

- 모든 다중 바이트 정수는 **리틀 엔디언 고정 폭**입니다. C++ 구조체의 메모리 배치를 파일에 쓰지 않습니다.
- 페이지 번호(`PageId`)는 u64이고, 파일 오프셋은 `pageId × pageSize`입니다(넘침 검사 포함).
- 체크섬은 CRC-32C(Castagnoli, Compressoryta 구현)입니다. 체크섬은 **손상 감지용**이며 인증이나 서명이 아닙니다([Security.md](Security.md)).
- 페이지 크기: 4096(기본) · 8192 · 16384 · 32768 · 65536. 다섯 가지 모두 자동 시험을 거쳤습니다.

## 2. 파일 헤더 (페이지 0의 처음 256바이트)

| 오프셋 | 형식 | 필드 |
|---|---|---|
| 0 | u8[8] | 매직 `89 44 41 54 59 0D 0A 1A` (`\x89DATY\r\n\x1A`) |
| 8 | u16 | formatVersion (= 1) |
| 10 | u16 | minReaderVersion (= 1): 이 파일을 읽을 수 있는 가장 오래된 리더의 포맷 버전 |
| 12 | u32 | headerSize (= 256) |
| 16 | u32 | pageSize |
| 20 | u32 | 예약 (0) |
| 24 | u8[16] | databaseId (UUID v4, Axiontela `Uuid::generateV4`) |
| 40 | u64 | requiredFeatures: 모르는 비트가 있으면 열지 않음 |
| 48 | u64 | compatFeatures: 모르는 비트는 무시 |
| 56 | u64 | readOnlyCompatFeatures: 모르는 비트가 있으면 읽기 전용으로만 열 수 있음 |
| 64 | u64 | pageCount (페이지 0 포함) |
| 72 | u64 | freeListHead (0 = 없음) |
| 80 | u64 | freePageCount |
| 88 | u64 | catalogRoot: 카탈로그 B+ Tree 루트 |
| 96 | u64 | nextCollectionId |
| 104 | u64 | lastCommittedTx |
| 112 | u64 | walGeneration: 이 상태와 짝을 이루는 WAL 세대 |
| 120 | u64 | checkpointLsn: 마지막 체크포인트가 반영한 WAL LSN |
| 128 | u64 | createdUnixMs |
| 136 | u64 | collectionCount |
| 144..251 | | 예약 (0이어야 함) |
| 252 | u32 | CRC-32C(바이트 0..251) |

페이지 0에서 256바이트 뒤는 0으로 채웁니다. 헤더를 열 때는 다음 순서로 검사합니다.

1. 매직
2. 체크섬
3. 버전: `minReaderVersion`이 1보다 크면 UnsupportedFormat. `formatVersion`이 더 높아도 `minReaderVersion`이 1이면
   **읽기 전용으로만** 엽니다. 쓰기로 열면 UnsupportedFormat입니다.
4. headerSize = 256
5. 페이지 크기
6. 예약 영역이 0인지
7. 필수 기능
8. 값 범위: 2 ≤ pageCount ≤ 2^48, 헤더가 가리키는 모든 페이지 ID < pageCount, freePageCount < pageCount, walGeneration ≥ 1

복구 뒤에는 파일 크기가 `pageCount × pageSize` 이상인지도 확인합니다.

### Feature Flags (0.1.0)

| 비트 | 종류 | 이름 | 의미 |
|---|---|---|---|
| required bit 0 | 필수 | ValueCompression | 압축된 값이 한 번이라도 기록됨. 압축을 모르는 리더는 열지 않음 |

압축 기능 없이 빌드한 라이브러리는 bit 0을 알아보지만, 압축된 값을 읽을 때는 `UnsupportedFeature`를 반환합니다
([Compression.md](Compression.md)).

## 3. 공통 페이지 헤더 (페이지 1 이상, 24바이트)

| 오프셋 | 형식 | 필드 |
|---|---|---|
| 0 | u32 | CRC-32C(페이지 전체, 이 필드는 0으로 간주) |
| 4 | u8 | type: 1 Leaf · 2 Internal · 3 Overflow · 4 Free |
| 5 | u8 | version (= 1) |
| 6 | u16 | flags (0) |
| 8 | u64 | pageId: 위치와 일치해야 함 (잘못 쓰인 페이지 감지) |
| 16 | u64 | txId: 이 페이지를 마지막으로 바꾼 트랜잭션 |

디스크나 WAL에서 읽은 페이지는 쓰기 전에 체크섬, ID, 종류, 버전을 모두 검사합니다. 하나라도 어긋나면
`ChecksumMismatch` 또는 `Corrupted`를 반환합니다.

## 4. 페이지 종류

- **Leaf / Internal** (B+ Tree 노드): 레이아웃은 [RecordFormat.md](RecordFormat.md)에 있습니다.
- **Overflow**: 24 u32 dataLength · 32 u64 next · 40 u64 owner(컬렉션 ID) · 48~ 데이터. 한 페이지에 `pageSize − 48`바이트가 들어갑니다.
  사슬의 길이는 값 크기로 정해지므로 순환 참조가 있어도 무한 순회가 일어나지 않습니다.
- **Free**: 24 u64 next(다음 빈 페이지). Free List는 단일 연결 목록이며, 길이는 `freePageCount`와 일치해야 합니다(검증 대상).

## 5. 카탈로그

카탈로그는 owner 0인 B+ Tree입니다. 키는 컬렉션 이름(UTF-8, 1~255바이트, 제어 문자 금지)이고, 값은 48바이트 디스크립터입니다.

| 오프셋 | 형식 | 필드 |
|---|---|---|
| 0 | u16 | descriptorVersion (= 1) |
| 2 | u8 | compression (0 None · 1 LZ4 · 2 Zstd) |
| 4 | u32 | compressionLevel (i32) |
| 8 | u32 | compressionMinSize |
| 16 | u64 | collectionId (≥ 1, < nextCollectionId, 유일) |
| 24 | u64 | root (컬렉션 B+ Tree 루트) |
| 32 | u64 | recordCount |
| 40 | u64 | createdTx |

열 때 카탈로그 전체를 읽어 디스크립터와 헤더(`collectionCount`, `nextCollectionId`)의 일관성을 확인합니다.

## 6. 데이터베이스 생성

생성은 `<path>.creating-<random>` 임시 파일에 헤더, 빈 카탈로그, 동기화까지 끝낸 다음 `rename-no-replace`
(Windows `MoveFileExW` without REPLACE, Linux `renameat2(RENAME_NOREPLACE)`, 그 밖의 POSIX는 `link`+`unlink`)로 옮기고
디렉터리를 동기화합니다. 이 방식으로 다음을 보장합니다.

- 기존 파일을 덮어쓰지 않습니다(`CreateNew`이고 파일이 이미 있으면 `AlreadyExists`).
- 같은 이름의 `-wal` 파일이 남아 있으면 생성을 거부합니다(다른 데이터베이스의 WAL을 새 파일에 재생하는 사고를 막기 위해).
- 생성 도중 프로세스가 죽어도 반쯤 만들어진 `.daty`가 남지 않습니다.

## 7. 호환성 규칙

| 상황 | 결과 |
|---|---|
| 매직 불일치, 256바이트보다 짧은 파일 | `UnsupportedFormat` (파일에 손대지 않음) |
| 헤더 체크섬 불일치 | `ChecksumMismatch`. WAL에 페이지 0 이미지가 있으면 복구로 고칩니다([Recovery.md](Recovery.md)) |
| minReaderVersion > 1 (이 리더보다 새 포맷만 읽을 수 있는 파일) | `UnsupportedFormat` |
| 모르는 required feature | `UnsupportedFeature` |
| 더 새로운 formatVersion(minReaderVersion = 1), 모르는 readOnlyCompat feature | 읽기 전용으로만 열림(쓰기로 열면 `UnsupportedFormat`) |
| 지원하지 않는 페이지 크기 | `UnsupportedFormat` |

손상된 파일을 자동으로 초기화하거나 덮어쓰지 않습니다. 열기에 실패하면 파일은 그대로 남습니다.
