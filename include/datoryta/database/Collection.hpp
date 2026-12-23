#pragma once
// Collection — 정렬된 Key-Value 저장소 (B+ Tree Primary Index 하나). docs/Collections.md · docs/QueryEngine.md
//
//   auto users = db->openOrCreateCollection("users");
//   auto tx = db->beginWrite();
//   users->put(*tx, "user_0001", "Player");
//   tx->commit();
//   auto v = users->get("user_0001");             // Result<std::string> — 없으면 NotFound
//   auto page = users->scanPrefix("user_", 100);  // Result<std::vector<Record>>
//
// 키 규칙 (docs/RecordFormat.md)
// - 키는 1 바이트 이상의 임의 바이트열. 빈 키는 InvalidArgument.
// - 정렬: 부호 없는 바이트 사전식 (memcmp) — 앞부분이 같으면 짧은 키가 앞. 로캘 · Unicode 정규화를 하지 않는다.
//   정수 키는 encodeU64Key / encodeI64Key (빅 엔디언 · 부호 비트 뒤집기) 로 넣으면 숫자 순서가 된다 (KeyEncoding.hpp).
// - 최대 키 크기: min(limits.maxKeySize, maxKeySizeForPage(pageSize)). 최대 값 크기: limits.maxValueSize.
//   큰 값은 Overflow Page 사슬에 저장된다. 빈 값은 허용된다.
//
// 읽기 함수는 트랜잭션을 받는 형태와 받지 않는 형태가 있다. 받지 않으면 그 호출만의 읽기 트랜잭션을 쓴다.
// 쓰기 함수는 WriteTransaction 을 받는다. 받지 않는 형태 (put(key, value) 등) 는 한 연산짜리 트랜잭션을 만들어 커밋한다.
//
// 검색 구분: get · contains · scan 의 범위 · 접두사는 모두 B+ Tree 인덱스를 쓴다 (O(log n) 위치 찾기 + 순차).
// ScanOptions::filter 는 인덱스가 고른 범위 안의 레코드를 하나씩 검사한다 (전체 순회가 될 수 있다).
//
// 핸들: 컬렉션 ID 로 가리킨다 — 이름이 바뀌어도 유효하고, 삭제되면 연산이 NotFound.
// 스레드 안전: Collection 핸들은 여러 스레드에서 함께 써도 된다 (트랜잭션 규칙은 Transaction.hpp).

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <datoryta/database/Options.hpp>
#include <datoryta/database/Transaction.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace detail {
class Engine;
struct CursorState;
}

using CollectionId = u64;

// 소유하는 레코드
struct Record {
    std::string key;
    std::string value;
    friend bool operator==(const Record&, const Record&) = default;
};
using OwnedRecord = Record;

// 빌린 레코드 (커서가 다음으로 움직이기 전까지 유효)
struct RecordView {
    std::string_view key;
    std::string_view value;
};

struct KeyValue {
    BytesView key;
    BytesView value;
};

struct CollectionInfo {
    std::string name;
    CollectionId id = 0;
    u64 recordCount = 0;
    CollectionOptions options;
};

struct ScanOptions {
    // 범위 (인덱스). 없으면 처음 · 끝까지
    std::optional<std::string> lowerBound;
    bool lowerInclusive = true;
    std::optional<std::string> upperBound;
    bool upperInclusive = false;
    // 접두사 (인덱스 범위로 바뀐다). 범위와 함께 쓰면 둘 다 만족해야 한다
    std::string prefix;
    bool reverse = false;   // 내림차순
    u64 limit = 0;          // 0 = limits.maxScanResults 까지 (넘으면 LimitExceeded)
    // 페이지 처리: 이 키 다음부터 (진행 방향 기준, 이 키는 빼고). 앞 페이지의 마지막 키를 넣는다
    std::optional<std::string> startAfter;
    bool keysOnly = false;  // 값을 읽지 않는다 (value 는 빈 문자열)
    // 사용자 필터 (인덱스가 고른 범위 안에서 레코드마다 부른다). false 면 결과에서 뺀다 — limit 에 세지 않는다
    std::function<bool(std::string_view key, std::string_view value)> filter;
};

// 양방향 커서. 트랜잭션보다 오래 쓰면 InvalidState. 쓰기 트랜잭션에서 커서를 연 채로 그 트랜잭션이 데이터를 바꾸면
// 커서는 다음 이동에서 마지막 키 위치로 다시 찾아간다 (지워진 키는 건너뛴다).
class DATORYTA_API Cursor {
public:
    Cursor() noexcept;
    Cursor(Cursor&&) noexcept;
    Cursor& operator=(Cursor&&) noexcept;
    Cursor(const Cursor&) = delete;
    Cursor& operator=(const Cursor&) = delete;
    ~Cursor();

    [[nodiscard]] Status seekFirst();
    [[nodiscard]] Status seekLast();
    // key 이상인 첫 레코드
    [[nodiscard]] Status seek(BytesView key);
    // key 이하인 마지막 레코드
    [[nodiscard]] Status seekForPrev(BytesView key);
    [[nodiscard]] Status next();
    [[nodiscard]] Status prev();

    // 레코드 위에 있는가 (끝을 지나면 false)
    [[nodiscard]] bool valid() const noexcept;
    // valid() 일 때만. 다음 이동까지 유효
    [[nodiscard]] std::string_view key() const noexcept;
    // 값을 읽는다 (Overflow Page · 압축 해제). 다음 이동까지 유효
    [[nodiscard]] Result<std::string_view> value();

    explicit Cursor(std::unique_ptr<detail::CursorState> state) noexcept;

private:
    std::unique_ptr<detail::CursorState> state_;
};

class DATORYTA_API Collection {
public:
    Collection() noexcept;
    ~Collection();
    Collection(const Collection&);
    Collection& operator=(const Collection&);
    Collection(Collection&&) noexcept;
    Collection& operator=(Collection&&) noexcept;

    [[nodiscard]] CollectionId id() const noexcept { return id_; }
    // 핸들을 연 때의 이름 (이름 바꾸기를 따라가지 않는다 — 현재 이름은 info())
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] bool isValid() const noexcept { return engine_ != nullptr; }

    // ---- 쓰기 ----
    [[nodiscard]] Status put(WriteTransaction& tx, BytesView key, BytesView value, PutMode mode = PutMode::Upsert);
    [[nodiscard]] Status insert(WriteTransaction& tx, BytesView key, BytesView value) {
        return put(tx, key, value, PutMode::InsertOnly);
    }
    [[nodiscard]] Status update(WriteTransaction& tx, BytesView key, BytesView value) {
        return put(tx, key, value, PutMode::UpdateOnly);
    }
    // 지웠으면 true, 없었으면 false
    [[nodiscard]] Result<bool> erase(WriteTransaction& tx, BytesView key);
    // 항목 순서대로 넣는다 (같은 키가 두 번 나오면 뒤의 것이 남는다). 하나라도 실패하면 트랜잭션이 Failed
    [[nodiscard]] Status putBatch(WriteTransaction& tx, std::span<const KeyValue> items, PutMode mode = PutMode::Upsert);
    // 지운 개수
    [[nodiscard]] Result<u64> eraseBatch(WriteTransaction& tx, std::span<const BytesView> keys);
    // 모든 레코드를 지운다 (페이지를 Free List 로 돌려준다)
    [[nodiscard]] Status clear(WriteTransaction& tx);

    // 한 연산짜리 트랜잭션 (만들고 커밋한다)
    [[nodiscard]] Status put(BytesView key, BytesView value, PutMode mode = PutMode::Upsert);
    [[nodiscard]] Result<bool> erase(BytesView key);

    // ---- 읽기 ----
    // 없으면 NotFound
    [[nodiscard]] Result<std::string> get(const Transaction& tx, BytesView key) const;
    [[nodiscard]] Result<std::string> get(BytesView key) const;
    // 없으면 nullopt
    [[nodiscard]] Result<std::optional<std::string>> find(const Transaction& tx, BytesView key) const;
    [[nodiscard]] Result<std::optional<std::string>> find(BytesView key) const;
    // out 에 값을 담는다 (버퍼 재사용). 있으면 true
    [[nodiscard]] Result<bool> getInto(const Transaction& tx, BytesView key, std::string& out) const;
    [[nodiscard]] Result<bool> getInto(BytesView key, std::string& out) const;
    [[nodiscard]] Result<bool> contains(const Transaction& tx, BytesView key) const;
    [[nodiscard]] Result<bool> contains(BytesView key) const;
    [[nodiscard]] Result<u64> count(const Transaction& tx) const;
    [[nodiscard]] Result<u64> count() const;

    [[nodiscard]] Result<std::vector<Record>> scan(const Transaction& tx, const ScanOptions& options = {}) const;
    [[nodiscard]] Result<std::vector<Record>> scan(const ScanOptions& options = {}) const;
    [[nodiscard]] Result<std::vector<Record>> scanPrefix(BytesView prefix, u64 limit = 0) const;
    [[nodiscard]] Result<std::vector<Record>> scanPrefix(const Transaction& tx, BytesView prefix, u64 limit = 0) const;
    // [begin, end) — end 가 비면 끝까지
    [[nodiscard]] Result<std::vector<Record>> scanRange(BytesView begin, BytesView end, u64 limit = 0) const;
    [[nodiscard]] Result<std::vector<Record>> scanRange(const Transaction& tx, BytesView begin, BytesView end,
                                                       u64 limit = 0) const;

    [[nodiscard]] Result<Cursor> cursor(const Transaction& tx) const;
    [[nodiscard]] Result<CollectionInfo> info(const Transaction& tx) const;
    [[nodiscard]] Result<CollectionInfo> info() const;

    Collection(std::shared_ptr<detail::Engine> engine, CollectionId id, std::string name) noexcept;

private:
    std::shared_ptr<detail::Engine> engine_;
    CollectionId id_ = 0;
    std::string name_;
};

} // namespace datoryta
