# 복구 (Recovery)

상태: **Verified**: 프로세스 비정상 종료(자식 프로세스 `_Exit`) 기준, Windows 11 x64, NTFS, MSVC 빌드.
전원 차단이나 OS 크래시는 **Unverified**입니다([Durability.md](Durability.md)).

## 열 때의 결정 (Engine::recover)

데이터베이스 헤더의 세대를 `D`, WAL 헤더의 세대를 `W`라고 하면 다음과 같이 결정합니다.

| 상태 | 동작 |
|---|---|
| WAL 파일 없음 | WAL을 세대 D로 새로 만듭니다(읽기 전용이면 만들지 않음) |
| WAL의 databaseId 또는 pageSize가 다름 | `Corrupted` ("WAL file belongs to a different database"): 아무것도 바꾸지 않음 |
| `W == D` | WAL을 스캔합니다. 커밋된 트랜잭션이나 버릴 끝부분이 있으면 **재생**합니다. 없으면 같은 세대로 이어서 씁니다 |
| `W + 1 == D` | 체크포인트가 헤더를 쓴 뒤 WAL을 비우기 전에 끊긴 경우입니다. WAL 내용은 이미 반영되었으므로 세대 D로 비웁니다 |
| 그 밖 | `Corrupted` (세대 불일치): 아무것도 바꾸지 않음 |
| WAL 헤더 손상, 길이 ≤ 64 | 만들거나 비우는 도중 끊긴 경우입니다. 원본을 `-wal.discarded-<n>`으로 보존한 뒤 새로 만듭니다 |
| WAL 헤더 손상, 뒤에 기록 있음 | 세대 D를 가정하고 스캔합니다. 커밋된 트랜잭션이 하나라도 있으면 `Corrupted` (**버리지 않고 거부**)를 반환하고, 없으면 보존 후 새로 만듭니다 |
| 데이터베이스 헤더 손상(체크섬, 구조) | WAL에 커밋된 페이지 0 이미지가 있으면 그것으로 재생하고, 없으면 원래 오류를 반환합니다(파일은 그대로) |

## 재생 (replay)

1. 버릴 끝부분(커밋되지 않았거나 손상된 기록)이 있으면 원본 WAL 전체를 `<db>-wal.discarded-<n>`으로 **복사해 남깁니다**
   (`preserveDiscardedWal`, 기본 켜짐).
2. 커밋된 트랜잭션의 페이지 이미지(페이지마다 마지막 이미지)를 데이터 파일에 쓰고 sync합니다.
3. 세대를 `W + 1`로 올린 헤더를 쓰고 sync합니다.
4. WAL을 새 세대로 비웁니다.

어느 단계에서 끊겨도 다시 열면 같은 결과가 나옵니다. 2단계에서 끊기면 `W == D`이므로 처음부터 다시 재생하고(이미지는
멱등), 3단계 뒤에 끊기면 `W + 1 == D`이므로 WAL만 비웁니다. 시험 "crash during recovery is repeatable"이
`recovery.after_apply`와 `recovery.after_header_sync`에서 강제 종료한 뒤 다시 열어 확인합니다.

**읽기 전용으로 열면** 파일을 바꾸지 않습니다. 재생할 이미지를 메모리 오버레이로 버퍼 풀에 올려 커밋된 상태를 보여 주고,
`RecoveryReport::appliedInMemoryOnly = true`로 표시합니다. 시험이 열기 전후로 파일의 바이트가 같은지 확인합니다.

`Database::recoveryReport()`: `performed`, `transactionsApplied`, `pagesApplied`, `discardedBytes`,
`appliedInMemoryOnly`, `preservedWalPath`.

## 지키는 원칙

- 손상된 데이터베이스를 자동으로 초기화하지 않습니다. 사용자 데이터가 있는 파일을 덮어쓰지 않습니다.
- 커밋된 기록이 있는 WAL을 조용히 버리지 않습니다. 커밋되지 않은 끝부분도 원본을 남긴 뒤에 버립니다.
- 다른 데이터베이스의 WAL(databaseId 불일치)은 재생하지 않습니다.
- 복구 뒤 카탈로그를 전부 읽어 일관성을 확인합니다. 무결성 전체 검사는 `Database::verify()`([Integrity.md](Integrity.md))로 합니다.

## 비정상 종료 시험 (tests/crash)

`crash_worker`는 독립 자식 프로세스입니다. 지정한 크래시 지점에 N번째로 도달하면 `_Exit(42)`로 즉시 종료합니다
(소멸자, 버퍼 flush, 체크포인트 없음). 부모는 다시 열어 다음을 검사합니다.

- 확인된 커밋 보존: 워커가 commit 성공 직후 `<db>.progress`에 기록한 마지막 트랜잭션을 `ack`라고 하면,
  복구된 카운터는 `ack ≤ counter ≤ ack + 1`이어야 합니다(+1은 commit 도중 종료되어 응답을 못 한 트랜잭션).
- 원자성: 각 트랜잭션은 20개 키를 넣고 하나를 지우며 카운터를 바꿉니다. 복구된 상태가 정확히 `counter`번째 트랜잭션까지
  모두 반영된 상태와 같아야 합니다(부분 반영 금지).
- `verify()` 통과
- 반복 가능성: 한 번 더 닫았다 열어도 같은 상태

| 시험 | 크래시 지점 | 결과 (Windows x64, NTFS) |
|---|---|---|
| 쓰기 단계마다 강제 종료 | `wal.before_write` · `wal.after_write` · `wal.before_sync` · `wal.after_sync` · `commit.after_install` · `checkpoint.before_flush` · `data.before_page_write` (캐시 축출 · 체크포인트 · 파일 확장 중 데이터 페이지 쓰기) · `checkpoint.page_written` · `checkpoint.after_flush_sync` · `checkpoint.after_header_sync` · `checkpoint.after_wal_reset` — 각각 1 · 3 · 9번째 도달 (33회 실행, 지점마다 최소 한 번은 실제로 종료됐는지 확인) | 통과 |
| Commit 기록 도중 잘린 쓰기 | `wal.torn_write`: 트랜잭션 기록의 처음 1 · 31 · 33 · 100 · 4200 · 9000바이트만 쓰고 종료 | 6/6 통과 (잘린 트랜잭션은 버려짐) |
| 복구 도중 강제 종료 | `recovery.after_apply` · `recovery.after_header_sync` | 2/2 통과 |

시험한 내구성 모드는 `Durability::Full`, 파일 시스템은 NTFS(Windows 11 Pro 26300)입니다. Linux에서는 ext4(Docker/WSL2)에서
같은 시험을 통과했습니다. xfs와 macOS(APFS)는 **Unverified**입니다.

## 장애 주입 시험 (tests/fault)

`FaultBackend`가 `StorageBackend`를 감싸 N번째 IO를 실패시키거나 짧게 만듭니다(WAL만, 데이터 파일만, 또는 둘 다).

| 장애 | 확인한 동작 |
|---|---|
| WAL 쓰기 실패, 짧은 쓰기, DiskFull | commit 실패 → 실패 상태(쓰기 거부) → 다시 열면 그 전까지 커밋된 데이터 그대로 |
| WAL sync 실패 | commit 실패. 다시 열면 그 트랜잭션은 전부 있거나 전부 없음 |
| 체크포인트 중 데이터 파일 쓰기 실패, DiskFull, sync 실패 | 체크포인트 실패, WAL이 그대로 진실의 원천. 다시 열면 모든 커밋 보존 |
| 읽기 실패, 짧은 읽기 | `IoError` 또는 `Corrupted`. 잘못된 값을 돌려주지 않음 |
| 손상된 데이터 페이지 | 읽기 시 `ChecksumMismatch`, `verify()`가 보고 |
| 손상된 헤더 | 열기 거부, 파일 바이트 변경 없음 |
| 손상된 WAL 끝부분 | 커밋된 앞부분만 재생하고 원본 보존 |
| 트랜잭션 크기, 데이터베이스 크기 한도 | `LimitExceeded`. 트랜잭션은 rollback만 가능 |

**메모리 할당 실패 주입은 하지 않았습니다**(Unverified). 할당 실패(`std::bad_alloc`)는 공개 API 경계에서
`OutOfMemory`로 바뀌지만, 엔진 내부의 모든 할당 지점을 시험하지는 않았습니다.
