# 메모리와 소유권

## C++ API

| 객체 | 소유권과 수명 |
|---|---|
| `Database` | 엔진을 공유 소유하는 이동 전용 핸들. `close()` 또는 마지막 소멸 때 닫습니다 |
| `Collection` | 엔진의 공유 참조 + 컬렉션 ID. 복사 가능. `Database`가 닫힌 뒤에는 `InvalidState` |
| `ReadTransaction` / `WriteTransaction` | 이동 전용. 소멸 시 end / rollback |
| `Cursor` | 이동 전용. 트랜잭션보다 오래 쓰면 `InvalidState`(정의되지 않은 동작이 아님) |
| `Result<std::string>` · `std::vector<Record>` | 호출자가 소유하는 사본 |
| `getInto(key, std::string& out)` | 호출자 버퍼를 재사용(할당 줄이기) |
| `RecordView` / `Cursor::key()` / `Cursor::value()` | 빌린 `string_view`. 커서가 다음으로 움직이거나 트랜잭션이 끝나기 전까지 유효 |
| `BytesView` 입력 | 호출 동안만 빌림 |

수명 문제는 상태 플래그로 막습니다. 끝난 트랜잭션, 닫힌 데이터베이스, 삭제된 컬렉션을 사용하면 메모리를 잘못 접근하는 대신
오류(`InvalidState` / `NotFound`)를 반환합니다. 커서는 트랜잭션 상태를 공유 소유하므로 트랜잭션 객체가 사라져도 매달린 포인터가
되지 않습니다.

## 페이지 메모리

- 캐시 페이지는 `shared_ptr<const PageBuf>`입니다. 읽기는 참조를 쥐고(Pin), 커밋은 새 버퍼로 교체합니다. 쥔 버퍼는 바뀌지
  않습니다.
- 쓰기 트랜잭션의 전용 사본은 트랜잭션이 소유하고, 크기는 `maxTransactionSize`로 제한합니다.
- 캐시 크기는 `cacheSize`로 제한합니다. 모든 페이지가 고정되면 잠시 넘깁니다.
- Overflow 값과 압축 해제 출력은 기록된 크기를 한도와 먼저 비교한 뒤 할당합니다.

## C ABI

[C_API.md](C_API.md)를 보세요. SDK가 할당한 메모리는 `daty_buffer_free`로만 해제합니다(`malloc`/`free` 짝을 호출자 런타임과 섞지 않음).
