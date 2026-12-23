# 백업과 복원

상태: **Implemented · Verified**.

```cpp
DatabaseBackup::create(*db, "backup.daty");              // 일관된 전체 백업
auto report = DatabaseBackup::verify("backup.daty");     // 무결성 검사
DatabaseBackup::restore("backup.daty", "game.daty");     // 대상이 있으면 AlreadyExists
DatabaseBackup::createPackage(*db, "backup.tar.zst");    // Archive 기능: 스냅샷 + manifest.json
DatabaseBackup::restorePackage("backup.tar.zst", "game.daty");
```

## 일관성

실행 중인 데이터베이스 파일을 그대로 복사하지 **않습니다**. 데이터 파일만 복사하면 WAL에 있는 커밋이 빠지고, 복사 도중의
체크포인트가 섞일 수 있기 때문입니다. 백업은 **읽기 트랜잭션 하나의 스냅샷**에서 다음 순서로 진행합니다.

1. 헤더와 커밋된 모든 페이지(체크포인트 전 페이지 포함, 버퍼 풀에서)를 읽어 새 데이터베이스 파일을 씁니다.
2. 결과는 WAL이 필요 없는 완결된 `.daty`입니다(WAL 세대 1). 원본과 **같은 데이터베이스 ID**를 유지합니다. 백업과 원본은
   같은 데이터베이스의 두 시점이며, `lastCommittedTransaction`이 백업 시점을 나타냅니다.
3. 백업하는 동안 다른 스레드의 읽기와 쓰기 트랜잭션은 계속 진행되고, **커밋은 백업이 끝나기를 기다립니다**(`lockTimeout`,
   [Concurrency.md](Concurrency.md)). 큰 데이터베이스를 백업할 때는 `lockTimeout`을 고려하세요.

## 안전 규칙

| 상황 | 동작 |
|---|---|
| 대상 파일이 있음 | `AlreadyExists`. `overwrite = true`이면 바꿉니다(백업 대상 파일은 사용자 데이터가 아닌 것으로 보고 이전 파일을 지움). 그 파일이 열려 있으면 `Busy` |
| 대상이 원본 데이터베이스 자신 | `InvalidArgument` |
| 대상 옆에 `-wal`이 있음 | 거부합니다(엉뚱한 WAL이 백업에 재생되는 것을 막음) |
| 쓰기 | 같은 폴더의 임시 파일 `<target>.daty-tmp-<n>`에 쓰고 sync하고 **검증까지 통과한 뒤에** rename-no-replace, 디렉터리 sync. 검증에 실패하면 이전 백업은 그대로입니다. 실패하면 임시 파일을 지웁니다 |
| 검증 | 기본(`verify = true`)으로 임시 파일을 다시 열어 `verify()`한 뒤에만 대상 이름으로 옮깁니다 |

## 복원

1. 백업을 읽기 전용으로 열어 검증합니다. 실패하면 **대상을 건드리지 않습니다**.
2. 백업 옆에 `-wal`이 있으면 거부합니다(백업은 WAL 없는 완결 파일이어야 함).
3. 대상이 있으면: `overwrite`가 없으면 `AlreadyExists`. 있으면 대상의 배타 잠금을 시도해(열려 있으면 `Busy`) 기존 파일과 WAL을
   `<target>.pre-restore-<n>`(`-wal`)으로 **옮겨 보존**합니다. 기존 데이터를 지우지 않습니다.
4. 백업을 임시 파일로 복사하고 sync한 뒤 대상 이름으로 옮깁니다. 실패하면 임시 파일을 지우고 기존 파일을 원래 이름으로
   되돌립니다. 되돌리지 못하거나 그 사이에 프로세스가 죽으면 기존 파일은 보존 이름으로 남아 있습니다.

## 백업 패키지 (선택: `DATORYTA_ENABLE_ARCHIVE`, Archivoryta 0.1.0)

`.tar.zst` 안에 `database.daty`(검증된 스냅샷)와 `manifest.json`을 담습니다.

```json
{"format":"datoryta-backup","formatVersion":1,"datoryta":"0.1.0","fileFormatVersion":1,"pageSize":4096,
 "pageCount":291,"lastCommittedTransaction":42,"databaseId":"…","bytes":1191936,"sha256":"…"}
```

복원할 때는 다음을 확인합니다.

- 매니페스트 크기(64 KiB 이하)와 필드
- 압축을 임시 폴더 `<target>.unpack-<n>`에 풀고(Archivoryta의 안전한 추출)
- SHA-256 검사(`ChecksumMismatch`)
- 위의 `restore`

임시 폴더는 성공하든 실패하든 지웁니다. SHA-256은 전송·보관 중 손상 감지용이며 서명이 아닙니다(인증은 향후 Cryptoryta).

## 시험

- 백업 중 동시 쓰기
- 백업 검증, 다시 열기, 데이터 비교
- 덮어쓰기 거부, 자기 자신 대상 거부
- 손상된 백업 복원 거부(대상 유지)
- 열린 대상 복원 `Busy`
- `overwrite` 복원 시 이전 파일 보존
- 패키지 왕복
- 패키지 SHA-256 불일치 거부
- CLI backup/restore

## Planned

Online(커밋을 막지 않는) 백업, 증분·차등 백업, Point-in-Time Recovery, 원격 백업, 백업 암호화(Cryptoryta).
