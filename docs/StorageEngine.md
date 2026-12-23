# 저장 엔진

상태: **Implemented · Verified**.

Datoryta는 자체 페이지 기반 저장 엔진입니다. 외부 데이터베이스 라이브러리를 쓰지 않습니다.

## 구성 요소

| 명세 이름 | 0.1.0의 실제 형태 |
|---|---|
| Database | `datoryta::Database`(공개). 열기·만들기·닫기, 트랜잭션, 컬렉션, 유지보수 |
| DatabaseOptions | `DatabaseOptions`(모드, 읽기 전용, 페이지 크기, 내구성, 캐시, 체크포인트, 잠금 시간 제한, 한도, 백엔드) |
| DatabaseLimits | `DatabaseLimits`([Security.md](Security.md)) |
| StorageEngine | 내부 `detail::Engine`. 공개하지 않습니다 |
| StorageBackend · StorageFile | 공개 추상화(`storage/StorageBackend.hpp`). 사용자 구현을 `DatabaseOptions::backend`로 넣을 수 있습니다 |
| StorageOptions | `FileOpenOptions`(열기 모드, 쓰기 여부) + `DatabaseOptions` |
| StorageCursor · StorageIterator | `Cursor`(양방향, 트랜잭션에 묶임)와 `scan` 결과(`std::vector<Record>`) |
| MemoryStorage | `createMemoryStorage()`: 프로세스 메모리 안의 이름 있는 파일. `Database::openInMemory()`가 사용합니다 |
| FileStorage | `fileStorage()`: Windows(`CreateFileW`, `ReadFile`/`WriteFile` OVERLAPPED 위치 지정, `FlushFileBuffers`, `LockFileEx`, `MoveFileExW`), POSIX(`pread`/`pwrite`, `fdatasync`/`F_FULLFSYNC`, `flock`, `renameat2`/`link`) |
| MemoryMappedStorage · EncryptedStorage · RemoteStorage | Planned. 공개 API 없음 |

## 기본 동작

| 기능 | API |
|---|---|
| 생성 | `Database::create(path)` 또는 `open(path, {.mode = OpenMode::CreateNew})`. 기존 파일은 절대 덮어쓰지 않습니다 |
| 열기 | `Database::open(path, options)` (`OpenOrCreate` 기본, `OpenExisting`) |
| 닫기 | `close()`: 체크포인트(`checkpointOnClose`) → WAL 비우기 → 잠금 해제. 소멸자도 같은 일을 하며 오류는 무시합니다 |
| 읽기 전용 | `options.readOnly = true`: 공유 잠금. 쓰기는 `ReadOnly`, 복구는 메모리에서만 |
| 상태 | `info()`, `statistics()`, `recoveryReport()` |
| 동기화 | `sync()`(WAL 동기화, NoSync 모드에서 명시적 영속화), `checkpoint()` |
| 검증 | `verify()` ([Integrity.md](Integrity.md)) |
| 메모리 데이터베이스 | `Database::openInMemory()`: WAL 없음. 원자성과 격리는 유지하고 영속성은 없습니다 |

## 64비트 안전성

크기와 오프셋은 모두 u64이고, `pageId × pageSize`나 오프셋 덧셈은 넘침 검사(`mulOverflows`, `addOverflows`)를 거칩니다.
페이지 수 상한은 2^48(헤더 검사)이고, 실제 상한은 `limits.maxDatabaseSize`(기본 1 TiB)입니다. 32비트 플랫폼은 지원 대상이
아닙니다.

## 사용자 저장 백엔드 규약

[`StorageBackend.hpp`](../include/datoryta/storage/StorageBackend.hpp) 주석에 있습니다. 요약하면 다음과 같습니다.

- `writeAt`은 전부 쓰거나 오류입니다.
- `readAt`은 EOF에서만 짧게 읽을 수 있습니다.
- `sync`는 영속 저장 장치까지 내려보내야 합니다.
- 공간 부족은 `DiskFull`, 잠금 실패는 `Busy`로 보고합니다.

장애 주입 시험의 `FaultBackend`가 이 경로로 동작합니다.
