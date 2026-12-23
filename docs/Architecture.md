# 아키텍처

## 모듈과 의존 방향

```
 CLI (src/cli)            C API (src/c_api)
        \                    /
         ▼                  ▼
   Database · Collection · Transaction · Cursor     (공개: include/datoryta/database)
   Backup · Integrity                               (공개: include/datoryta/maintenance)
                     │
                     ▼
               Engine (src/engine)        트랜잭션 관리 · 카탈로그 · 커밋 · 체크포인트 · 복구 · 검증
          ┌──────────┼───────────┬───────────────┐
          ▼          ▼           ▼               ▼
   BTree (Index)  ValueCodec   WAL (wal)     BufferPool (buffer)
   (btree)        (record)        │               │
          └──────┬───┘            │               │
                 ▼                ▼               ▼
          PageFormat (page): 파일 헤더 · 페이지 헤더 · 체크섬 · Free 페이지
                                  │
                                  ▼
          StorageBackend (storage): FileStorage (Windows / POSIX) · MemoryStorage · 사용자 백엔드
                                  │
                                  ▼
          Core (core): Error/Result · Types · Limits · KeyEncoding · Checksum · Version
                                  │
                                  ▼
          Axiontela (Base · Text · Utility) · Compressoryta (CRC-32C · LZ4 · Zstd)
```

화살표는 의존 방향입니다. 아래 계층은 위 계층을 모릅니다. 순환 의존은 없습니다.

## 명세 모듈과의 대응 (0.1.0)

| 명세 모듈 | 구현 위치 | 상태 |
|---|---|---|
| Core | `core/` | Implemented |
| Database | `engine/Database.cpp`, `database/Database.hpp` | Implemented |
| Storage | `storage/` (`StorageBackend`, `StorageFile`, FileStorage, MemoryStorage) | Implemented |
| Page | `page/PageFormat` + `Engine`의 할당/해제(Free List) | Implemented |
| Buffer · Cache | `buffer/BufferPool` (LRU) | Implemented |
| Record | `record/ValueCodec` (값 저장 형식, 압축 헤더), B+ Tree 셀 | Implemented |
| Collection | `engine/Collection.cpp`, 카탈로그 | Implemented |
| Index | `btree/BTree` (Primary Index 전용) | Implemented |
| Query | `Collection::scan` / `ScanOptions` / `Cursor` | Implemented (구조화 질의 없음) |
| Transaction · Concurrency | `engine/Engine` (TxState, WriterSlot, Gate), OS 파일 잠금 | Implemented |
| Recovery | `engine/Recovery.cpp`, `wal/` | Implemented |
| Compression | `record/ValueCodec` → Compressoryta | Implemented (선택) |
| Backup | `maintenance/Backup*.cpp` → Archivoryta (패키지, 선택) | Implemented |
| Diagnostics | `Database::statistics/info/verify/recoveryReport` | Implemented |
| C API · CLI | `c_api/`, `cli/` | Implemented |
| Schema · Migration(데이터) | — | Planned (0.2.0). 파일 포맷 마이그레이션 정책은 [Migration.md](Migration.md) |
| SQL · Document · TimeSeries · Vector · Replication · Distributed · Server · Connector | — | Planned. 공개 헤더 없음 |

구현하지 않은 모듈에는 빈 헤더나 가짜 API를 두지 않습니다.

## 데이터 경로

**읽기**: `Collection::get` → (자체 읽기 트랜잭션) → `BTree::find` → `PageContext::read`
(쓰기 트랜잭션이면 전용 사본, 아니면 `BufferPool::get` → 캐시 또는 데이터 파일 + 페이지 검증) → 리프 셀 → `ValueCodec::decode`
(Overflow 사슬, 압축 해제).

**쓰기**: `Collection::put(tx, …)` → `ValueCodec::encode` → `BTree::put` → `PageContext::mutate` (페이지를 처음 바꿀 때 전용 사본을
만듦) / `allocate` (Free List 또는 파일 끝) → 커밋: 카탈로그·헤더 갱신 → 체크섬 → WAL append + sync → BufferPool 설치.

**체크포인트**와 **복구**는 [WAL.md](WAL.md)와 [Recovery.md](Recovery.md)를 참고하세요.

## 형제 SDK 사용

| SDK | 사용하는 기능 | 필수 |
|---|---|---|
| Axiontela 0.3.0 | `Uuid::generateV4`(데이터베이스 ID), UTF-8 디코딩(컬렉션 이름 검사), `Sha256`과 `toHex`(백업 패키지 매니페스트), `axiontela::Error`와의 오류 변환(`Error::toAxiontelaError`), 버전 정보 | 예 |
| Compressoryta 0.1.0 | CRC-32C(페이지·WAL 체크섬), LZ4 Frame과 Zstandard(값 압축) | 예 (압축 사용은 선택) |
| Archivoryta 0.1.0 | `.tar.zst` 백업 패키지 쓰기·읽기 | 선택 (`DATORYTA_ENABLE_ARCHIVE`) |
| Serivexa 0.2.0 | CLI의 JSON 출력과 export/import(JSON Lines, Base64). 라이브러리는 링크하지 않음. Archivoryta의 패키지 설정이 Serivexa를 찾으므로 Archive 기능을 켜도 필요 | CLI 전용 |
| Nexoryta, Mathoryta, Computoryta, Cryptoryta | 사용하지 않음 (향후) | 아니오 |

Axiontela의 파일 IO는 쓰지 않습니다. 저장 엔진에는 위치 지정 읽기·쓰기, 파일별 sync, OS 파일 잠금, rename-no-replace,
디렉터리 sync가 필요한데 Axiontela 0.3.0의 IO 모듈에는 이것들이 없습니다. 그래서 `storage/`에 OS 계층을 두었습니다
([Dependencies.md](Dependencies.md)).
