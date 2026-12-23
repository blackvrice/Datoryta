# 시작하기

## 1. 프로젝트에 추가

```cmake
find_package(Datoryta 0.1 CONFIG REQUIRED)
target_link_libraries(MyApplication PRIVATE Datoryta::Datoryta)
```

패키지와 의존 SDK의 위치를 `CMAKE_PREFIX_PATH`에 넣습니다([Installation.md](Installation.md)). C++23이 필요합니다.

## 2. 저장하고 읽기

```cpp
#include <datoryta/Datoryta.hpp>
using namespace datoryta;

int main() {
    auto db = Database::open("application.daty");
    if (!db) { /* db.error().describe() */ return 1; }
    auto users = db->openOrCreateCollection("users");
    if (!users) return 1;

    auto tx = db->beginWrite();
    if (!tx) return 1;
    if (auto r = users->put(*tx, "user_0001", "Player"); !r) return 1;
    if (auto c = tx->commit(); !c) return 1;

    auto value = users->get("user_0001");        // 없으면 ErrorCode::NotFound
    auto found = users->find("user_9999");       // 없으면 nullopt
    auto page  = users->scanPrefix("user_", 100);
    return value && found && page ? 0 : 1;
}
```

모든 함수는 `Result<T>`(`std::expected<T, Error>`) 또는 `Status`를 반환합니다. 반환값을 확인하지 않으면 경고가 납니다.

## 3. 알아 둘 것

- **여러 건은 한 트랜잭션으로 묶으세요.** `put(key, value)`는 매번 커밋하고 동기화합니다([Performance.md](Performance.md)).
- **읽기 트랜잭션을 오래 열어 두지 마세요.** 커밋은 진행 중인 읽기가 끝나기를 기다립니다. 같은 스레드에서 읽기를 연 채로
  커밋하면 `Busy`로 끝납니다([Concurrency.md](Concurrency.md)).
- **숫자 키는 인코딩하세요.** `encodeU64Key(id)`를 쓰면 숫자 순서로 정렬됩니다([DataTypes.md](DataTypes.md)).
- **`.daty`와 `.daty-wal`은 한 쌍입니다.** 파일을 복사해 백업하지 말고 `DatabaseBackup::create`를 쓰세요([BackupRestore.md](BackupRestore.md)).
- commit이 `Busy`가 아닌 오류를 반환하면 데이터베이스는 쓰기를 거부합니다. 다시 열면 복구가 상태를 정합니다([Recovery.md](Recovery.md)).

예제: `examples/quickstart.cpp`, `examples/save_game.cpp`(정수 키, 배치, 커서, 백업), `examples/c_example.c`(C ABI).
