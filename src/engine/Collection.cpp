// Collection — 정렬된 Key-Value 저장소. docs/Collections.md · docs/QueryEngine.md
//
// 오류와 트랜잭션 상태:
// - 입력 검증 (빈 키 · 크기 한도 · 없는 컬렉션) · 모드 위반 (InsertOnly 에 있는 키, UpdateOnly 에 없는 키) 은 아무것도
//   바꾸기 전에 실패하므로 트랜잭션은 계속 쓸 수 있다.
// - 페이지를 바꾸는 도중의 오류 (IO · 손상 · 트랜잭션 크기 한도) 는 트랜잭션을 Failed 로 만든다.

#include <datoryta/database/Collection.hpp>

#include <datoryta/core/KeyEncoding.hpp>

#include "core/Internal.hpp"
#include "engine/CursorState.hpp"
#include "record/ValueCodec.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

using detail::BTree;
using detail::CollectionDescriptor;
using detail::TreeHandle;
using detail::TxState;

namespace {

std::unexpected<Error> noEngine() { return makeError(ErrorCode::InvalidState, "collection handle is empty"); }

TxState* stateOf(const Transaction& tx) { return tx.state().get(); }

Status checkKey(const detail::Engine& e, std::string_view key) {
    if (key.empty()) {
        return makeError(ErrorCode::InvalidArgument, "keys must not be empty");
    }
    if (key.size() > e.effectiveMaxKeySize()) {
        return makeError(ErrorCode::LimitExceeded, "key is " + std::to_string(key.size()) +
                                                       " bytes; the maximum is " +
                                                       std::to_string(e.effectiveMaxKeySize()));
    }
    return {};
}

// 모드 위반 · 입력 오류처럼 아무것도 바꾸지 않은 오류인가
bool leavesTxUsable(const Error& e, bool modeCheck) {
    return modeCheck && (e.code == ErrorCode::AlreadyExists || e.code == ErrorCode::NotFound);
}

// 읽기: 주어진 트랜잭션 또는 그 호출만의 읽기 트랜잭션으로 f(TxState&) 를 실행한다
template <typename F>
auto withRead(const std::shared_ptr<detail::Engine>& engine, const Transaction* tx, F&& f) -> decltype(f(std::declval<TxState&>())) {
    if (!engine) {
        return noEngine();
    }
    return detail::guarded([&]() -> decltype(f(std::declval<TxState&>())) {
        if (tx) {
            if (!stateOf(*tx)) {
                return makeError(ErrorCode::InvalidState, "transaction is empty");
            }
            if (auto s = engine->checkTx(*stateOf(*tx), false); !s) {
                return std::unexpected(s.error());
            }
            return f(*stateOf(*tx));
        }
        auto own = engine->beginRead(engine->options().lockTimeout);
        if (!own) {
            return std::unexpected(own.error());
        }
        auto r = f(**own);
        engine->endRead(**own);
        return r;
    });
}

Result<std::optional<std::string>> findImpl(detail::Engine& e, TxState& tx, u64 id, std::string_view key) {
    if (auto s = checkKey(e, key); !s) {
        if (s.error().code == ErrorCode::LimitExceeded) {
            return std::optional<std::string>{}; // 이렇게 긴 키는 저장될 수 없다
        }
        return std::unexpected(s.error());
    }
    auto d = e.collectionById(tx, id);
    if (!d) {
        return std::unexpected(d.error());
    }
    auto ctx = e.context(tx);
    auto found = BTree::find(*ctx, TreeHandle{d->root, d->id}, key);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (!*found) {
        return std::optional<std::string>{};
    }
    std::string out;
    if ((*found)->flags & detail::kCellCompressed) {
        std::string stored;
        if (auto s = BTree::readStored(*ctx, **found, d->id, stored); !s) {
            return std::unexpected(s.error());
        }
        if (auto s = detail::decodeValue(stored, true, e.options().limits, out); !s) {
            return std::unexpected(s.error());
        }
    } else if (auto s = BTree::readStored(*ctx, **found, d->id, out); !s) {
        return std::unexpected(s.error());
    }
    return std::optional<std::string>(std::move(out));
}

// 쓰기 트랜잭션 하나의 put (검증 포함)
Status putImpl(detail::Engine& e, TxState& tx, u64 id, std::string_view key, std::string_view value, PutMode mode) {
    if (auto s = e.checkTx(tx, true); !s) {
        return s;
    }
    if (auto s = checkKey(e, key); !s) {
        return s;
    }
    if (value.size() > e.options().limits.maxValueSize) {
        return makeError(ErrorCode::LimitExceeded, "value is " + std::to_string(value.size()) +
                                                       " bytes; limits.maxValueSize is " +
                                                       std::to_string(e.options().limits.maxValueSize));
    }
    if (mode != PutMode::Upsert && mode != PutMode::InsertOnly && mode != PutMode::UpdateOnly) {
        return makeError(ErrorCode::InvalidArgument, "unknown put mode");
    }
    auto d = e.collectionById(tx, id);
    if (!d) {
        return std::unexpected(d.error());
    }
    auto encoded = detail::encodeValue(value, d->options.compression == ValueCompression::None ||
                                                      value.size() < d->options.compressionMinSize
                                                  ? CollectionOptions{}
                                                  : d->options);
    if (!encoded) {
        return std::unexpected(encoded.error());
    }
    auto ctx = e.context(tx);
    TreeHandle tree{d->root, d->id};
    auto r = BTree::put(*ctx, tree, key, encoded->bytes, encoded->compressed, mode);
    if (!r) {
        if (!leavesTxUsable(r.error(), mode != PutMode::Upsert)) {
            tx.failed = true;
        }
        return std::unexpected(r.error());
    }
    if (encoded->compressed) {
        tx.usedCompression = true;
    }
    CollectionDescriptor nd = *d;
    nd.root = tree.root;
    if (*r == detail::PutOutcome::Inserted) {
        ++nd.count;
    }
    e.updateCollection(tx, nd);
    return {};
}

Result<bool> eraseImpl(detail::Engine& e, TxState& tx, u64 id, std::string_view key) {
    if (auto s = e.checkTx(tx, true); !s) {
        return std::unexpected(s.error());
    }
    if (key.empty()) {
        return makeError(ErrorCode::InvalidArgument, "keys must not be empty");
    }
    if (key.size() > e.effectiveMaxKeySize()) {
        return false;
    }
    auto d = e.collectionById(tx, id);
    if (!d) {
        return std::unexpected(d.error());
    }
    auto ctx = e.context(tx);
    TreeHandle tree{d->root, d->id};
    auto r = BTree::erase(*ctx, tree, key);
    if (!r) {
        tx.failed = true;
        return std::unexpected(r.error());
    }
    if (*r) {
        CollectionDescriptor nd = *d;
        nd.root = tree.root;
        if (nd.count == 0) {
            tx.failed = true;
            return detail::corrupted("collection record count is inconsistent", nd.name);
        }
        --nd.count;
        e.updateCollection(tx, nd);
    }
    return *r;
}

// ---- 스캔 ----

struct Bounds {
    std::optional<std::string> lower;
    bool lowerInclusive = true;
    std::optional<std::string> upper;
    bool upperInclusive = false;
    bool empty = false;
};

void tightenLower(Bounds& b, const std::string& k, bool inclusive) {
    if (!b.lower) {
        b.lower = k;
        b.lowerInclusive = inclusive;
        return;
    }
    const int c = compareKeys(k, *b.lower);
    if (c > 0 || (c == 0 && !inclusive)) {
        b.lower = k;
        b.lowerInclusive = inclusive;
    }
}

void tightenUpper(Bounds& b, const std::string& k, bool inclusive) {
    if (!b.upper) {
        b.upper = k;
        b.upperInclusive = inclusive;
        return;
    }
    const int c = compareKeys(k, *b.upper);
    if (c < 0 || (c == 0 && !inclusive)) {
        b.upper = k;
        b.upperInclusive = inclusive;
    }
}

Bounds makeBounds(const ScanOptions& o) {
    Bounds b;
    if (o.lowerBound) {
        tightenLower(b, *o.lowerBound, o.lowerInclusive);
    }
    if (o.upperBound) {
        tightenUpper(b, *o.upperBound, o.upperInclusive);
    }
    if (!o.prefix.empty()) {
        tightenLower(b, o.prefix, true);
        auto succ = prefixSuccessor(o.prefix);
        if (!succ.empty()) {
            tightenUpper(b, succ, false);
        }
    }
    if (o.startAfter) {
        if (o.reverse) {
            tightenUpper(b, *o.startAfter, false);
        } else {
            tightenLower(b, *o.startAfter, false);
        }
    }
    if (b.lower && b.upper) {
        const int c = compareKeys(*b.lower, *b.upper);
        if (c > 0 || (c == 0 && !(b.lowerInclusive && b.upperInclusive))) {
            b.empty = true;
        }
    }
    return b;
}

bool belowUpper(const Bounds& b, std::string_view k) {
    if (!b.upper) {
        return true;
    }
    const int c = compareKeys(k, *b.upper);
    return c < 0 || (c == 0 && b.upperInclusive);
}

bool aboveLower(const Bounds& b, std::string_view k) {
    if (!b.lower) {
        return true;
    }
    const int c = compareKeys(k, *b.lower);
    return c > 0 || (c == 0 && b.lowerInclusive);
}

Result<std::vector<Record>> scanImpl(detail::Engine& e, TxState& tx, u64 id, const ScanOptions& o) {
    const u64 maxResults = e.options().limits.maxScanResults;
    const u64 limit = o.limit == 0 ? maxResults : o.limit;
    if (limit > maxResults) {
        return makeError(ErrorCode::LimitExceeded, "scan limit exceeds limits.maxScanResults");
    }
    const bool limitIsCap = o.limit == 0; // 한도에 걸리면 LimitExceeded (잘린 결과를 성공처럼 돌려주지 않는다)
    auto d = e.collectionById(tx, id);
    if (!d) {
        return std::unexpected(d.error());
    }
    const Bounds b = makeBounds(o);
    std::vector<Record> out;
    if (b.empty) {
        return out;
    }
    auto ctx = e.context(tx);
    const TreeHandle tree{d->root, d->id};
    Result<std::optional<detail::LeafPosition>> start = std::optional<detail::LeafPosition>{};
    if (!o.reverse) {
        start = b.lower ? BTree::seekGE(*ctx, tree, *b.lower) : BTree::first(*ctx, tree);
    } else {
        start = b.upper ? BTree::seekLE(*ctx, tree, *b.upper) : BTree::last(*ctx, tree);
    }
    if (!start) {
        return std::unexpected(start.error());
    }
    if (!*start) {
        return out;
    }
    detail::LeafPosition pos = std::move(**start);
    std::string previous;
    bool first = true;
    std::string value;
    for (;;) {
        auto v = BTree::view(pos);
        if (!v) {
            return std::unexpected(v.error());
        }
        const std::string_view key = v->key(pos.index);
        if (!first) {
            const int c = compareKeys(key, previous);
            if ((!o.reverse && c <= 0) || (o.reverse && c >= 0)) {
                return detail::corrupted("leaf chain is out of key order", std::string(key));
            }
        }
        first = false;
        const bool inRange = o.reverse ? aboveLower(b, key) : belowUpper(b, key);
        if (!inRange) {
            break;
        }
        const bool edge = o.reverse ? !belowUpper(b, key) : !aboveLower(b, key); // 포함하지 않는 경계 키
        previous.assign(key);
        if (!edge) {
            value.clear();
            if ((!o.keysOnly || o.filter)) {
                if (auto s = detail::readValueAt(*ctx, pos, d->id, value); !s) {
                    return std::unexpected(s.error());
                }
            }
            if (!o.filter || o.filter(previous, value)) {
                if (out.size() >= limit) {
                    if (limitIsCap) {
                        return makeError(ErrorCode::LimitExceeded,
                                         "scan matched more than limits.maxScanResults records; use limit and startAfter");
                    }
                    break;
                }
                out.push_back(Record{previous, o.keysOnly ? std::string{} : value});
            }
        }
        auto moved = o.reverse ? BTree::prev(*ctx, pos, d->id) : BTree::next(*ctx, pos, d->id);
        if (!moved) {
            return std::unexpected(moved.error());
        }
        if (!*moved) {
            break;
        }
    }
    return out;
}

} // namespace

Collection::Collection() noexcept = default;
Collection::~Collection() = default;
Collection::Collection(const Collection&) = default;
Collection& Collection::operator=(const Collection&) = default;
Collection::Collection(Collection&&) noexcept = default;
Collection& Collection::operator=(Collection&&) noexcept = default;
Collection::Collection(std::shared_ptr<detail::Engine> engine, CollectionId id, std::string name) noexcept
    : engine_(std::move(engine)), id_(id), name_(std::move(name)) {}

// ---- 쓰기 ----

Status Collection::put(WriteTransaction& tx, BytesView key, BytesView value, PutMode mode) {
    if (!engine_) {
        return noEngine();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Status { return putImpl(*engine_, *tx.state(), id_, key.str(), value.str(), mode); });
}

Result<bool> Collection::erase(WriteTransaction& tx, BytesView key) {
    if (!engine_) {
        return noEngine();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Result<bool> { return eraseImpl(*engine_, *tx.state(), id_, key.str()); });
}

Status Collection::putBatch(WriteTransaction& tx, std::span<const KeyValue> items, PutMode mode) {
    if (!engine_) {
        return noEngine();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    if (items.size() > engine_->options().limits.maxBatchSize) {
        return makeError(ErrorCode::LimitExceeded, "batch exceeds limits.maxBatchSize");
    }
    return detail::guarded([&]() -> Status {
        for (const auto& kv : items) {
            if (auto s = putImpl(*engine_, *tx.state(), id_, kv.key.str(), kv.value.str(), mode); !s) {
                if (tx.state()->active) {
                    tx.state()->failed = true; // 일부만 반영된 배치를 커밋하지 않는다
                }
                return s;
            }
        }
        return {};
    });
}

Result<u64> Collection::eraseBatch(WriteTransaction& tx, std::span<const BytesView> keys) {
    if (!engine_) {
        return noEngine();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    if (keys.size() > engine_->options().limits.maxBatchSize) {
        return makeError(ErrorCode::LimitExceeded, "batch exceeds limits.maxBatchSize");
    }
    return detail::guarded([&]() -> Result<u64> {
        u64 erased = 0;
        for (const auto& k : keys) {
            auto r = eraseImpl(*engine_, *tx.state(), id_, k.str());
            if (!r) {
                if (tx.state()->active) {
                    tx.state()->failed = true;
                }
                return std::unexpected(r.error());
            }
            erased += *r ? 1 : 0;
        }
        return erased;
    });
}

Status Collection::clear(WriteTransaction& tx) {
    if (!engine_) {
        return noEngine();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Status {
        auto& st = *tx.state();
        if (auto s = engine_->checkTx(st, true); !s) {
            return s;
        }
        auto d = engine_->collectionById(st, id_);
        if (!d) {
            return std::unexpected(d.error());
        }
        auto ctx = engine_->context(st);
        if (auto s = BTree::destroy(*ctx, TreeHandle{d->root, d->id}); !s) {
            st.failed = true;
            return s;
        }
        auto root = BTree::create(*ctx, d->id);
        if (!root) {
            st.failed = true;
            return std::unexpected(root.error());
        }
        CollectionDescriptor nd = *d;
        nd.root = *root;
        nd.count = 0;
        engine_->updateCollection(st, nd);
        return {};
    });
}

Status Collection::put(BytesView key, BytesView value, PutMode mode) {
    if (!engine_) {
        return noEngine();
    }
    return detail::guarded([&]() -> Status {
        auto tx = engine_->beginWrite(engine_->options().lockTimeout);
        if (!tx) {
            return std::unexpected(tx.error());
        }
        WriteTransaction w(std::move(*tx));
        if (auto s = put(w, key, value, mode); !s) {
            return s;
        }
        return w.commit();
    });
}

Result<bool> Collection::erase(BytesView key) {
    if (!engine_) {
        return noEngine();
    }
    return detail::guarded([&]() -> Result<bool> {
        auto tx = engine_->beginWrite(engine_->options().lockTimeout);
        if (!tx) {
            return std::unexpected(tx.error());
        }
        WriteTransaction w(std::move(*tx));
        auto r = erase(w, key);
        if (!r) {
            return r;
        }
        if (auto s = w.commit(); !s) {
            return std::unexpected(s.error());
        }
        return r;
    });
}

// ---- 읽기 ----

Result<std::optional<std::string>> Collection::find(const Transaction& tx, BytesView key) const {
    return withRead(engine_, &tx, [&](TxState& st) { return findImpl(*engine_, st, id_, key.str()); });
}
Result<std::optional<std::string>> Collection::find(BytesView key) const {
    return withRead(engine_, nullptr, [&](TxState& st) { return findImpl(*engine_, st, id_, key.str()); });
}

namespace {
Result<std::string> requireFound(Result<std::optional<std::string>> r) {
    if (!r) {
        return std::unexpected(r.error());
    }
    if (!*r) {
        return makeError(ErrorCode::NotFound, "key not found");
    }
    return std::move(**r);
}
Result<bool> into(Result<std::optional<std::string>> r, std::string& out) {
    if (!r) {
        return std::unexpected(r.error());
    }
    if (!*r) {
        out.clear();
        return false;
    }
    out = std::move(**r);
    return true;
}
} // namespace

Result<std::string> Collection::get(const Transaction& tx, BytesView key) const { return requireFound(find(tx, key)); }
Result<std::string> Collection::get(BytesView key) const { return requireFound(find(key)); }
Result<bool> Collection::getInto(const Transaction& tx, BytesView key, std::string& out) const {
    return into(find(tx, key), out);
}
Result<bool> Collection::getInto(BytesView key, std::string& out) const { return into(find(key), out); }

namespace {
Result<bool> containsImpl(detail::Engine& e, TxState& st, u64 id, std::string_view key) {
    if (key.empty()) {
        return makeError(ErrorCode::InvalidArgument, "keys must not be empty");
    }
    if (key.size() > e.effectiveMaxKeySize()) {
        return false;
    }
    auto d = e.collectionById(st, id);
    if (!d) {
        return std::unexpected(d.error());
    }
    auto ctx = e.context(st);
    auto f = BTree::find(*ctx, TreeHandle{d->root, d->id}, key);
    if (!f) {
        return std::unexpected(f.error());
    }
    return f->has_value();
}
} // namespace

Result<bool> Collection::contains(const Transaction& tx, BytesView key) const {
    return withRead(engine_, &tx, [&](TxState& st) { return containsImpl(*engine_, st, id_, key.str()); });
}
Result<bool> Collection::contains(BytesView key) const {
    return withRead(engine_, nullptr, [&](TxState& st) { return containsImpl(*engine_, st, id_, key.str()); });
}

Result<u64> Collection::count(const Transaction& tx) const {
    return withRead(engine_, &tx, [&](TxState& st) -> Result<u64> {
        auto d = engine_->collectionById(st, id_);
        if (!d) {
            return std::unexpected(d.error());
        }
        return d->count;
    });
}
Result<u64> Collection::count() const {
    return withRead(engine_, nullptr, [&](TxState& st) -> Result<u64> {
        auto d = engine_->collectionById(st, id_);
        if (!d) {
            return std::unexpected(d.error());
        }
        return d->count;
    });
}

Result<std::vector<Record>> Collection::scan(const Transaction& tx, const ScanOptions& options) const {
    return withRead(engine_, &tx, [&](TxState& st) { return scanImpl(*engine_, st, id_, options); });
}
Result<std::vector<Record>> Collection::scan(const ScanOptions& options) const {
    return withRead(engine_, nullptr, [&](TxState& st) { return scanImpl(*engine_, st, id_, options); });
}

Result<std::vector<Record>> Collection::scanPrefix(BytesView prefix, u64 limit) const {
    ScanOptions o;
    o.prefix = prefix.toString();
    o.limit = limit;
    return scan(o);
}
Result<std::vector<Record>> Collection::scanPrefix(const Transaction& tx, BytesView prefix, u64 limit) const {
    ScanOptions o;
    o.prefix = prefix.toString();
    o.limit = limit;
    return scan(tx, o);
}
Result<std::vector<Record>> Collection::scanRange(BytesView begin, BytesView end, u64 limit) const {
    ScanOptions o;
    if (!begin.empty()) {
        o.lowerBound = begin.toString();
    }
    if (!end.empty()) {
        o.upperBound = end.toString();
    }
    o.limit = limit;
    return scan(o);
}
Result<std::vector<Record>> Collection::scanRange(const Transaction& tx, BytesView begin, BytesView end,
                                                  u64 limit) const {
    ScanOptions o;
    if (!begin.empty()) {
        o.lowerBound = begin.toString();
    }
    if (!end.empty()) {
        o.upperBound = end.toString();
    }
    o.limit = limit;
    return scan(tx, o);
}

Result<Cursor> Collection::cursor(const Transaction& tx) const {
    if (!engine_) {
        return noEngine();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Result<Cursor> {
        if (auto s = engine_->checkTx(*tx.state(), false); !s) {
            return std::unexpected(s.error());
        }
        if (auto d = engine_->collectionById(*tx.state(), id_); !d) {
            return std::unexpected(d.error());
        }
        auto st = std::make_unique<detail::CursorState>();
        st->tx = tx.state();
        st->collection = id_;
        st->modifications = tx.state()->modifications;
        return Cursor(std::move(st));
    });
}

namespace {
Result<CollectionInfo> infoImpl(detail::Engine& e, TxState& st, u64 id) {
    auto d = e.collectionById(st, id);
    if (!d) {
        return std::unexpected(d.error());
    }
    return CollectionInfo{d->name, d->id, d->count, d->options};
}
} // namespace

Result<CollectionInfo> Collection::info(const Transaction& tx) const {
    return withRead(engine_, &tx, [&](TxState& st) { return infoImpl(*engine_, st, id_); });
}
Result<CollectionInfo> Collection::info() const {
    return withRead(engine_, nullptr, [&](TxState& st) { return infoImpl(*engine_, st, id_); });
}

} // namespace datoryta
