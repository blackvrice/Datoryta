# 버퍼 풀 (페이지 캐시)

상태: **Implemented · Verified**.

| 명세 | 구현 |
|---|---|
| BufferPool · PageCache · CacheEntry | `buffer/BufferPool`(`Frame`: 페이지 버퍼, dirty, LSN, 오버레이 여부, LRU 위치) |
| CacheStatistics | 공개 `CacheStatistics`: capacityPages, cachedPages, dirtyPages, hits, misses, evictions, dirtyEvictions, hitRate() |
| Pin / Unpin | `PageRef`를 쥐는 동안 Pin. 교체 대상은 `use_count == 1`인 프레임뿐입니다 |
| Dirty Page | 커밋되었지만 데이터 파일에 아직 쓰지 않은 페이지 |
| Flush | 체크포인트가 `flushAll`(ID 순서로 쓰기) 후 sync |

## 정책

- **교체: LRU**. 구현과 검증이 단순해서 Clock 대신 골랐습니다.
- 크기: `DatabaseOptions::cacheSize`(기본 32 MiB, 최소 16페이지, 상한 `limits.maxCacheSize`).
- 캐시의 페이지 버퍼는 **불변**입니다. 쓰기 트랜잭션은 사본을 바꾸고, 커밋하면서 새 버퍼로 교체합니다. 그래서 읽기 트랜잭션이
  쥔 페이지는 커밋 때문에 바뀌지 않습니다.
- 모든 프레임이 고정되어 있으면 잠시 용량을 넘깁니다. 넘긴 만큼은 통계에 나타납니다.
- 같은 페이지를 두 번 읽어 들이지 않습니다. 페이지 ID당 프레임은 하나입니다.

## 트랜잭션과의 일관성

- 커밋되지 않은 변경은 캐시에 들어가지 않습니다(no-steal). 활성 트랜잭션의 페이지는 그 트랜잭션의 전용 사본에 있으므로
  캐시 교체의 영향을 받지 않습니다.
- **WAL 규칙**: dirty 페이지를 교체하면서 데이터 파일에 쓸 때는, 먼저 그 페이지를 담은 커밋의 LSN까지 WAL을 sync합니다.
- 읽기 전용 복구 오버레이는 교체하지도 쓰지도 않습니다.

## 알려진 한계 (0.1.0)

- 캐시 미스 때의 디스크 읽기를 **버퍼 풀 뮤텍스를 쥔 채로** 합니다. 데이터베이스가 캐시보다 크면 동시 읽기 스레드들이 IO에서
  직렬화됩니다. 1M 레코드 측정에서 4스레드 무작위 읽기가 단일 스레드보다 느렸습니다([Performance.md](Performance.md)).
  0.2.0에서 고칠 계획입니다(페이지 단위 로딩 표시 후 잠금 밖에서 IO).
- 캐시 용량 판단은 페이지 수 기준이며, 쓰기 트랜잭션의 전용 사본은 캐시 용량에 포함되지 않습니다(`maxTransactionSize`로 제한).
