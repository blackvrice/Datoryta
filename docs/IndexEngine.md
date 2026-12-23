# 인덱스 엔진

상태: **B+ Tree Primary Index: Implemented · Verified**. 그 밖의 인덱스는 Planned입니다.

컬렉션마다 B+ Tree 하나가 키를 정렬해 보관합니다(Primary Index = 키). 카탈로그도 같은 B+ Tree입니다(owner 0).

| 명세 | 0.1.0 |
|---|---|
| BPlusTree | `detail::BTree`(내부) |
| Index · IndexDescriptor | 컬렉션 디스크립터(root, count)가 인덱스 디스크립터 역할을 합니다. 별도 공개 타입은 없습니다 |
| IndexManager | 카탈로그. 보조 인덱스가 없으므로 별도 관리자는 없습니다 |
| IndexCursor | `Cursor`(seekFirst, seekLast, seek(≥), seekForPrev(≤), next, prev) |

## 연산

- **Insert / Update (Upsert)**: 리프를 찾아 넣습니다. 넘치면 바이트 기준으로 반으로 나누고(split) 구분 키를 부모로 올리며,
  루트가 나뉘면 높이가 1 늘어납니다.
- **Find**: 페이지 바이트에서 바로 이진 탐색합니다(디코드 없음).
- **Remove**: 빈 노드는 부모에서 떼어 내고 리프 형제 연결을 고칩니다. 1/4 미만으로 찬 노드는 형제와 합쳐서 한 페이지에
  들어가면 합칩니다(merge). 들어가지 않으면 그대로 둡니다. 재분배는 하지 않으며, 공간 관리는 "안전한 쪽"을 택했습니다.
  키 없는 루트는 접어서 높이를 줄입니다.
- **Range / Prefix Scan**: 시작 키 위치를 O(log n)에 찾은 뒤 리프 형제 연결을 따라 순차로 읽습니다.
- **Validation**: `verify()`가 다음 불변 조건을 검사합니다.
  - 키 엄격 오름차순
  - 부모 구분 키 범위
  - 모든 리프 같은 깊이
  - 리프 형제 연결이 키 순서이고 prev/next가 서로 맞음
  - owner
  - 루트가 아닌 리프는 비어 있지 않음
  - Overflow 사슬 길이와 소유자
  - 레코드 수가 디스크립터와 일치

## 검증

- 속성 시험: 무작위 삽입, 갱신, 삭제, 검색을 `std::map`과 비교하고, 다시 열기, rollback, `verify()`, 페이지 크기 4K·8K·64K,
  압축 컬렉션까지 포함합니다.
- 큰 셀(페이지당 3~5셀)과 긴 키로 "합칠 수 없는 형제" 경우를 일부러 만드는 회귀 시험이 있습니다. 이 결함은 1M 레코드
  벤치마크의 무작위 삭제에서 `Corrupted: empty key in node`로 드러났습니다. 관찰한 경우에는 손상된 노드가 커밋되기 전에 같은 트랜잭션의
  읽기 검증이 잡아내 트랜잭션이 실패했습니다. 같은 트랜잭션에서 다시 읽지 않았다면 커밋될 수도 있었던 결함입니다. 수정과 함께 쓰기 경로에도 방어 검사를 추가했습니다.
- 대량: 벤치마크에서 1,000,000개 레코드의 삽입, 갱신, 삭제 뒤 `verify()`를 실행했습니다([Performance.md](Performance.md)).

## Planned

Secondary, Composite, Unique(키 외), Hash, Full-Text, Spatial, Bitmap, Vector 인덱스. 0.2.0부터 단계적으로 추가합니다([ROADMAP.md](../ROADMAP.md)).
