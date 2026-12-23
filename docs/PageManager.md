# 페이지 관리

상태: **Implemented · Verified**.

## 페이지

- 크기: 4 KiB(기본), 8, 16, 32, 64 KiB. 만들 때 정하고(`DatabaseOptions::pageSize`), 열 때는 파일 값을 씁니다. 다섯 크기 모두
  통합 시험과 속성 시험(4K, 8K, 64K)을 거쳤습니다.
- 페이지 0은 파일 헤더입니다. 페이지 1 이상은 24바이트 공통 헤더(체크섬, 종류, 버전, ID, txId)를 가집니다([FileFormat.md](FileFormat.md)).
- 종류: Leaf, Internal(B+ Tree), Overflow(큰 값), Free.

명세의 구성 요소와 구현:

| 명세 | 구현 |
|---|---|
| Page · PageId · PageHeader · PageType | `page/PageFormat.hpp` (`PageId = u64`, `PageType`, `initPage`, `finalizePage`, `verifyPage`) |
| PageManager · PageAllocator | `Engine`의 `PageContext` 구현: `read`, `mutate`(트랜잭션 전용 사본), `allocate`, `release` |
| FreePageList | 헤더의 `freeListHead`/`freePageCount` + Free 페이지의 next 포인터 |
| PageGuard | `PageRef`(`shared_ptr<const PageBuf>`): 쥐고 있는 동안 캐시에서 교체되지 않습니다(Pin) |

## 할당과 해제

- `allocate`: Free List의 머리에서 꺼내고, 비어 있으면 파일 끝(`pageCount`)을 늘립니다. 꺼낸 Free 페이지는 종류를 확인하며,
  Free가 아니면 `Corrupted`를 반환합니다. `maxDatabaseSize`를 넘으면 `LimitExceeded`입니다.
- `release`: 페이지를 Free 페이지로 바꿔 Free List 머리에 넣습니다.
- **할당과 해제도 트랜잭션의 일부입니다.** 헤더 페이지(Free List 머리, 개수, pageCount)와 Free 페이지 내용이 트랜잭션 전용
  사본에서 바뀌고, 커밋 때 WAL에 함께 기록됩니다. Rollback하면 할당과 해제도 사라지고, 복구하면 커밋된 상태로 돌아옵니다.
- 같은 트랜잭션에서 해제한 페이지는 그 트랜잭션 안에서 다시 할당될 수 있습니다.
- 파일 크기는 줄이지 않습니다. Compact와 Vacuum은 Planned이고, 빈 페이지는 재사용됩니다.

## 무결성과 경계 검사

- 읽는 모든 페이지는 체크섬, ID 일치, 종류, 버전을 검사합니다(`verifyPage`). 실패하면 `ChecksumMismatch` 또는 `Corrupted`입니다.
- 모든 페이지 참조(자식, 형제, Overflow, Free next)는 `id < pageCount`이고 0(헤더)이 아니어야 합니다.
- Overflow 사슬의 길이는 값 크기로 정해지고, 소유자(컬렉션 ID)와 길이 필드를 페이지마다 확인합니다.
- `verify()`는 모든 페이지가 정확히 한 곳(트리, Overflow, Free List)에서만 참조되는지 확인합니다. 순환 참조, 중복 참조,
  고아 페이지를 찾아냅니다([Integrity.md](Integrity.md)).
