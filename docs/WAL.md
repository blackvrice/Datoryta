# Write-Ahead Log

상태: **Implemented · Verified** (자식 프로세스 강제 종료 시험, 잘린 쓰기, 손상 시험 — [Recovery.md](Recovery.md)).

## 방식

Datoryta 0.1.0의 WAL은 **물리적 redo 로그**입니다. 쓰기 트랜잭션이 바꾼 모든 페이지의 **커밋 직전 전체 이미지**와 끝을 알리는
Commit 기록을 남깁니다.

- 트랜잭션이 끝나기 전에는 바뀐 페이지가 데이터 파일이나 공유 버퍼 풀에 들어가지 않습니다(**no-steal**:
  트랜잭션 전용 사본에만 기록). 그래서 undo 로그가 필요 없습니다.
- 커밋된 페이지 이미지는 멱등입니다. 같은 이미지를 몇 번 적용해도 결과가 같아서, 복구가 중간에 끊겨도 다시 실행하면 됩니다.
- 페이지 0(파일 헤더)도 매 커밋마다 이미지로 기록됩니다(pageCount, Free List, 카탈로그 루트, lastCommittedTx).

전체 페이지 이미지 방식은 단순하고 검증하기 쉽지만, 작은 변경에도 페이지 단위로 기록합니다(쓰기 증폭).
델타 기록은 [ROADMAP.md](../ROADMAP.md)에 있습니다.

## 파일 `<db>-wal`

헤더 (64바이트):

| 오프셋 | 형식 | 필드 |
|---|---|---|
| 0 | u8[8] | 매직 `89 44 57 41 4C 0D 0A 1A` (`\x89DWAL\r\n\x1A`) |
| 8 | u16 | version (= 1) |
| 10 | u16 | 예약 |
| 12 | u32 | pageSize |
| 16 | u8[16] | databaseId (데이터베이스 헤더와 같아야 함 — 다른 데이터베이스의 WAL은 거부) |
| 32 | u64 | generation |
| 40 | u64 | startLsn |
| 48..59 | | 예약 |
| 60 | u32 | CRC-32C(바이트 0..59) |

기록 (32바이트 헤더 + 내용):

| 오프셋 | 형식 | 필드 |
|---|---|---|
| 0 | u32 | CRC-32C, **seed = generation**, 범위 [4, 32 + payloadLength) |
| 4 | u8 | type: 1 PageImage · 2 Commit |
| 5..7 | | 0 |
| 8 | u32 | payloadLength |
| 12 | u32 | 0 |
| 16 | u64 | lsn (startLsn부터 1씩 증가) |
| 24 | u64 | txId |

- PageImage 내용: `u64 pageId · u64 0 · page[pageSize]`
- Commit 내용: `u32 imageCount · u32 0 · u64 commitUnixMs`

체크섬 seed에 세대를 넣었기 때문에 WAL을 비우고 다시 쓸 때 이전 세대의 기록이 파일 뒤에 남아 있어도 유효한 기록으로
오인되지 않습니다.

## 읽기 (스캔) 규칙

스캔은 처음으로 무효한 기록을 만나면 멈춥니다. 무효로 보는 경우는 다음과 같습니다.

- CRC 불일치
- 알 수 없는 type
- 길이 불일치(PageImage는 정확히 `16 + pageSize`)
- LSN 불연속
- 한 트랜잭션 안에서 txId가 바뀜
- Commit의 imageCount가 실제와 다름
- 파일 끝

**Commit 기록이 있는 트랜잭션만** 적용합니다. 그 뒤의 바이트는 버려지는 끝부분(`discardedBytes`)입니다.
`limits.maxWalSize`를 넘는 WAL은 `LimitExceeded`입니다. 페이지 이미지 자체도 [FileFormat.md](FileFormat.md)의 페이지 검증
(체크섬, ID)을 거칩니다.

## 쓰기 순서 (커밋)

1. 트랜잭션 전용 페이지를 확정합니다. 카탈로그 갱신, 헤더 페이지, 각 페이지의 txId와 체크섬을 계산합니다.
2. 커밋 게이트를 얻습니다. 이 단계에서 활성 읽기 트랜잭션이 끝나기를 `lockTimeout`까지 기다립니다
   ([Concurrency.md](Concurrency.md)). 시간을 넘기면 `Busy`를 반환하고, 트랜잭션은 그대로 살아 있어 다시 commit할 수 있습니다.
3. WAL에 PageImage들과 Commit을 이어서 씁니다(파일 끝에 append).
4. `Durability::Full`이면 WAL을 `sync`합니다(Windows `FlushFileBuffers`, Linux `fdatasync`, macOS `fcntl(F_FULLFSYNC)`).
   **sync가 성공한 뒤에만 commit이 성공을 반환합니다.**
5. 페이지를 공유 버퍼 풀에 dirty 상태로 설치합니다. 이 시점부터 새 읽기 트랜잭션에 보입니다.
6. WAL이 `walCheckpointSize`(기본 16 MiB)를 넘으면 자동 체크포인트를 실행합니다.

3~4단계에서 쓰기나 sync가 실패하면(DiskFull, IoError, 잘린 쓰기) commit은 실패를 반환합니다. 데이터베이스는
**실패 상태**가 되어 이후 쓰기를 거부합니다(`IoError`). WAL 끝의 상태를 알 수 없기 때문이며, 다시 열면 복구가 정리합니다.
이 경우 트랜잭션이 디스크에 남았는지 여부는 확정되지 않습니다. 다시 열었을 때 전부 반영되어 있거나 전혀 없거나 둘 중 하나이고,
일부만 반영되는 경우는 없습니다(fault 시험 "sync failure all-or-nothing").

## 버퍼 풀과의 규칙 (WAL before data)

버퍼 풀이 캐시가 가득 차서 커밋된 dirty 페이지를 체크포인트 전에 데이터 파일로 내보내야 할 때는, 먼저 그 페이지를
기록한 LSN까지 WAL을 sync합니다(`syncTo(lsn)`). 따라서 데이터 파일에 있는 페이지 내용은 항상 영속화된 WAL로 다시 만들 수
있습니다. `Durability::NoSync`에서도 이 규칙은 유지됩니다.

## 체크포인트

순서 (`Database::checkpoint()`, 자동 체크포인트, `close()`):

1. WAL을 sync합니다.
2. 커밋된 모든 dirty 페이지를 데이터 파일에 쓰고 sync합니다(헤더 페이지는 아직 이전 세대 값).
3. `walGeneration + 1`, `checkpointLsn`을 적은 헤더 페이지를 **마지막에** 쓰고 sync합니다.
4. WAL을 새 세대로 비웁니다(헤더만 남기고 잘라 냄).

어느 단계에서 끊겨도 다음에 열 때 [Recovery.md](Recovery.md)의 세대 비교가 올바른 동작을 고릅니다. 4단계가 실패하면 디스크의
WAL 세대를 알 수 없으므로 데이터베이스는 실패 상태가 됩니다.

체크포인트는 쓰기 잠금을 잡고 실행되므로 그동안 다른 쓰기 트랜잭션은 시작하지 못합니다. 읽기 트랜잭션은 계속 진행됩니다
(데이터 파일에 쓰는 내용은 이미 커밋된 페이지입니다).
