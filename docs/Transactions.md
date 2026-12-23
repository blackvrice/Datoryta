# 트랜잭션

상태: **Implemented · Verified** (Single Writer + Multiple Readers).

## API

```cpp
auto tx = db->beginWrite();                       // Result<WriteTransaction>
users->put(*tx, "k", "v");
users->erase(*tx, "old");
if (auto c = tx->commit(); !c) { /* c.error() */ }
// commit 하지 않고 tx 가 소멸하면 rollback

auto rt = db->beginRead();                        // Result<ReadTransaction> — 시작 시점의 스냅샷
auto v = users->get(*rt, "k");
rt->end();                                        // 또는 소멸
```

트랜잭션을 받지 않는 읽기 함수(`users->get("k")`)는 그 호출만을 위한 읽기 트랜잭션을 씁니다. 트랜잭션을 받지 않는 쓰기 함수
(`users->put("k", "v")`)는 연산 하나짜리 쓰기 트랜잭션을 만들어 바로 커밋합니다.

## 동작

| 항목 | 0.1.0 |
|---|---|
| 쓰기 트랜잭션 수 | 한 번에 하나. 프로세스 안에서는 `WriterSlot`, 프로세스 사이에서는 파일 배타 잠금으로 보장합니다. 이미 있으면 `lockTimeout`까지 기다린 뒤 `Busy` |
| 변경 보관 | 트랜잭션 전용 페이지 사본(copy-on-write). 커밋 전에는 데이터 파일, WAL, 공유 캐시에 아무것도 쓰지 않습니다 |
| Rollback | 사본을 버립니다. 디스크에 아무것도 남지 않습니다 |
| 자기 변경 읽기 | 쓰기 트랜잭션 안의 읽기는 자기 변경을 봅니다 |
| 읽기 격리 | 읽기 트랜잭션은 시작 시점에 커밋된 상태를 끝까지 봅니다(Repeatable Read, 스냅샷). Phantom도 없습니다 |
| 커밋과 읽기 | 커밋은 진행 중인 읽기 트랜잭션이 모두 끝나야 새 상태를 공개합니다. `lockTimeout`을 넘기면 `Busy`이고 트랜잭션은 활성 상태로 남습니다(다시 commit하거나 rollback 가능). 커밋을 기다리는 동안 새 읽기 트랜잭션도 기다립니다 |
| 실패 처리 | 연산이 한도 초과, IO 오류, 손상 등으로 실패하면 트랜잭션은 Failed가 됩니다. 이후 연산과 commit은 `TransactionFailed`이고 rollback만 할 수 있습니다. `AlreadyExists`(InsertOnly)나 `NotFound`(UpdateOnly)처럼 아무것도 바꾸지 않은 실패는 트랜잭션을 유지합니다 |
| 끝난 뒤 사용 | commit, rollback, end 뒤의 사용과 `Database::close()` 뒤의 사용은 `InvalidState`. 커서도 마찬가지입니다 |
| 크기 | `limits.maxTransactionSize`(기본 1 GiB, 바꾼 페이지 바이트 합). 넘으면 `LimitExceeded`이고 트랜잭션은 Failed |

> **주의**: 같은 스레드에서 읽기 트랜잭션을 연 채로 쓰기 트랜잭션을 commit하면, 커밋이 그 읽기 트랜잭션을 기다리다가
> `Busy`로 끝납니다. 읽기 트랜잭션을 먼저 끝내세요.

## ACID 보장 범위 (0.1.0)

| 성질 | 보장 | 근거 |
|---|---|---|
| **Atomicity** | 한 트랜잭션의 변경은 전부 반영되거나 전혀 반영되지 않습니다(프로세스 종료, IO 실패 포함) | Commit 기록이 있는 트랜잭션만 재생합니다. 크래시, 잘린 쓰기, sync 실패 시험 |
| **Consistency** | B+ Tree, Free List, 카탈로그 불변 조건이 커밋마다 유지됩니다. 사용자 정의 제약(스키마, 고유성 외)은 없습니다 | 속성 시험의 `verify()`, 크래시 시험 |
| **Isolation** | 쓰기는 직렬(Single Writer). 읽기는 스냅샷(Repeatable Read). 쓰기 트랜잭션들 사이는 직렬이므로 Serializable입니다. 읽기와 쓰기 사이에는 Snapshot/MVCC가 없고, 커밋이 읽기를 기다립니다 | 동시성 시험 |
| **Durability** | `Durability::Full`: commit이 성공을 반환하면 WAL이 OS 동기화 API(fsync류)로 영속화된 뒤입니다. 프로세스 비정상 종료에 대해서는 시험으로 확인했습니다. 전원 차단과 OS 크래시는 OS와 저장 장치가 sync를 지키는지에 달려 있으며 시험하지 않았습니다 | [Durability.md](Durability.md) |
| | `Durability::NoSync`: commit은 WAL에 쓰지만 sync하지 않습니다. 프로세스 종료에는 OS 캐시 덕에 대개 살아남지만 보장하지 않으며, 전원 차단 시 마지막 트랜잭션들을 잃을 수 있습니다. 어느 경우든 원자성과 일관성은 유지됩니다 | |

구현하지 않은 것: Savepoint, MVCC, Snapshot Isolation(커밋이 읽기를 기다리지 않는 방식), Multi Writer, Optimistic Concurrency.
[ROADMAP.md](../ROADMAP.md)를 참고하세요.

## 컬렉션 관리도 트랜잭션

`createCollection`, `dropCollection`, `renameCollection`은 쓰기 트랜잭션 안에서 할 수 있고, rollback하면 되돌아갑니다.
삭제된 컬렉션의 페이지는 커밋 때 Free List로 돌아갑니다.
