# 질의 (Query)

0.1.0에는 SQL이나 구조화된 질의 언어가 없습니다. 실제로 실행되는 검색 API만 공개합니다.

| 기능 | API | 인덱스 사용 |
|---|---|---|
| 정확한 키 검색 | `get` · `find` · `getInto` · `contains` | 예(O(log n)) |
| 접두사 검색 | `scanPrefix(prefix, limit)`, `ScanOptions::prefix` | 예(`[prefix, prefixSuccessor(prefix))` 범위로 바뀜) |
| 범위 검색 | `scanRange(begin, end, limit)`(end 배타), `ScanOptions::lowerBound` / `upperBound` | 예 |
| 오름차순·내림차순 | `ScanOptions::reverse`, `Cursor::prev` | 예 |
| Limit | `ScanOptions::limit`(0 = `limits.maxScanResults`까지, 넘으면 `LimitExceeded`) | — |
| 커서 기반 페이지 처리 | `ScanOptions::startAfter`(앞 페이지의 마지막 키), 또는 `Cursor` | 예 |
| 키만 | `ScanOptions::keysOnly`(값을 읽지 않음, Overflow와 압축 해제 생략) | — |
| 사용자 필터 | `ScanOptions::filter`(`(key, value) → bool`) | **아니오**. 인덱스가 고른 범위 안의 레코드를 하나씩 검사합니다. 범위를 주지 않으면 전체 순회입니다. 걸러진 레코드는 limit에 세지 않습니다 |

```cpp
ScanOptions o;
o.prefix = "user_";
o.limit = 100;
auto page1 = users->scan(o);
o.startAfter = page1->back().key;        // 다음 페이지
auto page2 = users->scan(o);
```

여러 호출에 걸쳐 같은 스냅샷이 필요하면 읽기 트랜잭션을 넘기세요: `users->scan(*rt, o)`.

## Planned

Query, QueryBuilder, QueryExpression, QueryPlan, QueryExecutor와 WHERE, ORDER BY, LIMIT/OFFSET, GROUP BY, JOIN, 집계, Projection은
0.2.0(QueryBuilder, 필터, 정렬)과 0.3.0(SQL)에서 다룹니다. 지금은 공개 타입이 없습니다.
