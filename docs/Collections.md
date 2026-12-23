# 컬렉션

상태: **Implemented · Verified**. 0.1.0은 **Key-Value Collection**만 지원합니다. Table과 Document Collection은 Planned입니다.

```cpp
auto users = db->openOrCreateCollection("users");                 // 없으면 만든다 (한 연산짜리 트랜잭션)
auto logs  = db->createCollection("logs", {.compression = ValueCompression::Zstd});
auto list  = db->listCollections();                               // 이름 · ID · 레코드 수 · 옵션
db->renameCollection("logs", "events");
db->dropCollection("events");                                     // 페이지는 Free List 로
```

| 명세 | 구현 |
|---|---|
| Collection | `Collection` 핸들(컬렉션 ID로 가리킴, 복사 가능, 스레드 공유 가능) |
| CollectionId | `u64`(1부터, 재사용하지 않음) |
| CollectionOptions | 압축 알고리즘, 수준, 최소 크기 |
| Record · OwnedRecord | `Record{key, value}`(소유) |
| RecordView | `RecordView{key, value}`(빌림, 커서가 움직이기 전까지 유효) |
| RecordId | 없음. 레코드의 정체는 키입니다(Primary Key = 키) |

## 동작

- 이름: UTF-8, 1~255바이트, 제어 문자 금지. 대소문자를 구분합니다.
- 모든 관리 연산(생성, 삭제, 이름 변경)은 쓰기 트랜잭션 안에서 할 수 있고, rollback하면 되돌아갑니다.
  트랜잭션을 받지 않는 형태는 연산 하나짜리 트랜잭션입니다.
- 핸들은 ID로 가리키므로 이름이 바뀌어도 유효합니다. 삭제된 뒤의 연산은 `NotFound`입니다.
- 같은 이름의 컬렉션이 있으면 `createCollection`은 `AlreadyExists`입니다. 컬렉션 수 한도는 `limits.maxCollectionCount`
  (기본 4096)입니다.
- 컬렉션 통계: `info()`(레코드 수, O(1)), `Database::statistics()`(트리 높이, 리프·내부·Overflow 페이지 수, 키·값 바이트).
- `clear(tx)`: 트리를 통째로 해제하고 빈 트리를 만듭니다.
