#include "engine/Engine.hpp"

#include "core/Internal.hpp"
#include "core/TestHooks.hpp"
#include "storage/OsFile.hpp"
#include "record/ValueCodec.hpp"

#include <algorithm>
#include <cstring>
#include <set>

#include <axiontela/text/Utf8.hpp>
#include <axiontela/utility/Uuid.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

// ===================================================================================== 컬렉션 기술자

namespace {
constexpr u16 kDescriptorVersion = 1;
constexpr usize kDescriptorSize = 48;
} // namespace

std::string encodeDescriptor(const CollectionDescriptor& d) {
    std::string s(kDescriptorSize, '\0');
    auto* p = reinterpret_cast<std::byte*>(s.data());
    storeU16(p + 0, kDescriptorVersion);
    p[2] = static_cast<std::byte>(d.options.compression);
    storeU32(p + 4, static_cast<u32>(d.options.compressionLevel));
    storeU32(p + 8, d.options.compressionMinSize);
    storeU64(p + 16, d.id);
    storeU64(p + 24, d.root);
    storeU64(p + 32, d.count);
    storeU64(p + 40, d.createdTx);
    return s;
}

Result<CollectionDescriptor> decodeDescriptor(std::string_view name, std::string_view bytes) {
    if (bytes.size() != kDescriptorSize) {
        return corrupted("collection descriptor has an invalid size", std::string(name));
    }
    const auto* p = reinterpret_cast<const std::byte*>(bytes.data());
    if (loadU16(p) != kDescriptorVersion) {
        return makeError(ErrorCode::UnsupportedFormat, "unsupported collection descriptor version", std::string(name));
    }
    CollectionDescriptor d;
    d.name.assign(name);
    const u8 compression = static_cast<u8>(p[2]);
    if (compression > 2 || p[3] != std::byte{0}) {
        return corrupted("collection descriptor has an unknown compression id", std::string(name));
    }
    d.options.compression = static_cast<ValueCompression>(compression);
    d.options.compressionLevel = static_cast<int>(static_cast<i32>(loadU32(p + 4)));
    d.options.compressionMinSize = loadU32(p + 8);
    if (loadU32(p + 12) != 0) {
        return corrupted("collection descriptor reserved field is not zero", std::string(name));
    }
    d.id = loadU64(p + 16);
    d.root = loadU64(p + 24);
    d.count = loadU64(p + 32);
    d.createdTx = loadU64(p + 40);
    if (d.id == 0 || d.root == kNullPage) {
        return corrupted("collection descriptor has a null id or root", std::string(name));
    }
    return d;
}

Status validateCollectionName(std::string_view name) {
    if (name.empty() || name.size() > 255) {
        return makeError(ErrorCode::InvalidArgument, "collection name must be 1..255 bytes");
    }
    for (usize pos = 0; pos < name.size();) {
        const usize at = pos;
        const char32_t cp = axiontela::utf8::decodeNext(name, pos);
        if (cp == axiontela::utf8::kReplacement && name.substr(at, 3) != "\xEF\xBF\xBD") {
            return makeError(ErrorCode::InvalidArgument, "collection name is not valid UTF-8");
        }
        if (cp < 0x20 || cp == 0x7F) {
            return makeError(ErrorCode::InvalidArgument, "collection name contains a control character");
        }
    }
    return {};
}

// ===================================================================================== Gate · WriterSlot

Status Gate::enterRead(std::chrono::milliseconds timeout) {
    std::unique_lock l(m_);
    if (!cv_.wait_for(l, timeout, [&] { return !installing_ && waitingInstallers_ == 0; })) {
        return makeError(ErrorCode::Busy, "timed out waiting for a commit to finish (lockTimeout)");
    }
    ++readers_;
    return {};
}

void Gate::exitRead() noexcept {
    std::lock_guard l(m_);
    if (readers_ > 0) {
        --readers_;
    }
    cv_.notify_all();
}

Status Gate::beginInstall(std::chrono::milliseconds timeout) {
    std::unique_lock l(m_);
    ++waitingInstallers_;
    const bool ok = cv_.wait_for(l, timeout, [&] { return !installing_ && readers_ == 0; });
    --waitingInstallers_;
    if (!ok) {
        cv_.notify_all();
        return makeError(ErrorCode::Busy,
                         "timed out waiting for read transactions to end (lockTimeout) — the commit did not happen");
    }
    installing_ = true;
    return {};
}

void Gate::endInstall() noexcept {
    std::lock_guard l(m_);
    installing_ = false;
    cv_.notify_all();
}

u64 Gate::readers() const {
    std::lock_guard l(m_);
    return readers_;
}

Status WriterSlot::acquire(std::chrono::milliseconds timeout) {
    std::unique_lock l(m_);
    if (!cv_.wait_for(l, timeout, [&] { return !held_; })) {
        return makeError(ErrorCode::Busy, "another write transaction is active (lockTimeout)");
    }
    held_ = true;
    return {};
}

void WriterSlot::release() noexcept {
    std::lock_guard l(m_);
    held_ = false;
    cv_.notify_all();
}

TxState::~TxState() {
    if (active && engine) {
        if (write) {
            engine->rollback(*this);
        } else {
            engine->endRead(*this);
        }
    }
}

// ===================================================================================== 페이지 컨텍스트

namespace {

class ReadContext final : public PageContext {
public:
    ReadContext(Engine& e, u64 pageCount) noexcept : e_(e), pageCount_(pageCount) {}
    u32 pageSize() const noexcept override { return e_.pageSize(); }
    const DatabaseLimits& limits() const noexcept override { return e_.options().limits; }
    u64 pageCount() const noexcept override { return pageCount_; }
    Result<PageRef> read(PageId id) override {
        if (id == kNullPage || id >= pageCount_) {
            return corrupted("page id out of range", pageContext(id));
        }
        return e_.pool().get(id);
    }
    Result<PageBuf*> mutate(PageId) override { return makeError(ErrorCode::ReadOnly, "read transaction"); }
    Result<PageId> allocate(PageType) override { return makeError(ErrorCode::ReadOnly, "read transaction"); }
    Status release(PageId) override { return makeError(ErrorCode::ReadOnly, "read transaction"); }

private:
    Engine& e_;
    u64 pageCount_;
};

class WriteContext final : public PageContext {
public:
    WriteContext(Engine& e, TxState& tx) noexcept : e_(e), tx_(tx) {}
    u32 pageSize() const noexcept override { return e_.pageSize(); }
    const DatabaseLimits& limits() const noexcept override { return e_.options().limits; }
    u64 pageCount() const noexcept override { return tx_.header.pageCount; }

    Result<PageRef> read(PageId id) override {
        if (id == kNullPage || id >= tx_.header.pageCount) {
            return corrupted("page id out of range", pageContext(id));
        }
        if (auto it = tx_.dirty.find(id); it != tx_.dirty.end()) {
            return PageRef(it->second);
        }
        return e_.pool().get(id);
    }

    Result<PageBuf*> mutate(PageId id) override {
        if (id == kNullPage || id >= tx_.header.pageCount) {
            return corrupted("page id out of range", pageContext(id));
        }
        if (auto it = tx_.dirty.find(id); it != tx_.dirty.end()) {
            ++tx_.modifications; // 제자리 변경 — 이 페이지를 가리키던 커서 위치는 무효
            return it->second.get();
        }
        auto base = e_.pool().get(id);
        if (!base) {
            return std::unexpected(base.error());
        }
        auto copy = std::make_shared<PageBuf>(**base);
        return insert(id, std::move(copy));
    }

    Result<PageId> allocate(PageType type) override {
        PageId id = kNullPage;
        if (tx_.header.freeListHead != kNullPage) {
            id = tx_.header.freeListHead;
            auto page = read(id);
            if (!page) {
                return std::unexpected(page.error());
            }
            if (pageTypeOf(**page) != PageType::Free) {
                return corrupted("free list points to a page in use", pageContext(id));
            }
            const PageId next = loadU64((*page)->data() + kFreeNextOffset);
            if (next >= tx_.header.pageCount || tx_.header.freePageCount == 0) {
                return corrupted("free list is inconsistent", pageContext(id));
            }
            tx_.header.freeListHead = next;
            --tx_.header.freePageCount;
        } else {
            const u64 count = tx_.header.pageCount;
            u64 bytes = 0;
            if (mulOverflows(count + 1, e_.pageSize(), bytes) || bytes > limits().maxDatabaseSize) {
                return makeError(ErrorCode::LimitExceeded, "database would exceed limits.maxDatabaseSize");
            }
            id = count;
            ++tx_.header.pageCount;
        }
        auto buf = std::make_shared<PageBuf>(e_.pageSize());
        initPage(*buf, id, type);
        auto r = insert(id, std::move(buf));
        if (!r) {
            return std::unexpected(r.error());
        }
        return id;
    }

    Status release(PageId id) override {
        if (id == kNullPage || id >= tx_.header.pageCount) {
            return corrupted("cannot free an out-of-range page", pageContext(id));
        }
        auto buf = std::make_shared<PageBuf>(e_.pageSize());
        initPage(*buf, id, PageType::Free);
        storeU64(buf->data() + kFreeNextOffset, tx_.header.freeListHead);
        if (auto r = insert(id, std::move(buf)); !r) {
            return std::unexpected(r.error());
        }
        tx_.header.freeListHead = id;
        ++tx_.header.freePageCount;
        return {};
    }

private:
    Result<PageBuf*> insert(PageId id, std::shared_ptr<PageBuf> buf) {
        auto [it, inserted] = tx_.dirty.insert_or_assign(id, std::move(buf));
        if (inserted) {
            tx_.dirtyBytes += e_.pageSize();
            if (tx_.dirtyBytes > limits().maxTransactionSize) {
                return makeError(ErrorCode::LimitExceeded, "transaction exceeds limits.maxTransactionSize");
            }
        }
        ++tx_.modifications;
        return it->second.get();
    }
    Engine& e_;
    TxState& tx_;
};

} // namespace

std::unique_ptr<PageContext> Engine::context(TxState& tx) {
    if (tx.write) {
        return std::make_unique<WriteContext>(*this, tx);
    }
    std::lock_guard l(catalogMutex_);
    return std::make_unique<ReadContext>(*this, committed_.pageCount);
}

// ===================================================================================== 트랜잭션

Engine::Engine(std::filesystem::path path, DatabaseOptions options)
    : path_(std::move(path)), options_(std::move(options)) {}

Engine::~Engine() {
    if (!closed_.load()) {
        (void)close();
    }
}

u32 Engine::effectiveMaxKeySize() const noexcept {
    return std::min(options_.limits.maxKeySize, maxKeySizeForPage(committed_.pageSize));
}

std::chrono::milliseconds Engine::timeoutOf(const TransactionOptions& o) const noexcept {
    return o.lockTimeout.count() > 0 ? o.lockTimeout : options_.lockTimeout;
}

Status Engine::checkTx(const TxState& tx, bool needWrite) const {
    if (closed_.load()) {
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    if (!tx.active) {
        return makeError(ErrorCode::InvalidState, "transaction has ended");
    }
    if (tx.engine.get() != this) {
        return makeError(ErrorCode::InvalidArgument, "transaction belongs to another database");
    }
    if (needWrite && !tx.write) {
        return makeError(ErrorCode::InvalidArgument, "operation needs a write transaction");
    }
    if (tx.failed) {
        return makeError(ErrorCode::TransactionFailed, "transaction failed earlier; roll it back");
    }
    return {};
}

Result<std::shared_ptr<TxState>> Engine::beginRead(std::chrono::milliseconds timeout) {
    if (closed_.load()) {
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    if (auto s = gate_.enterRead(timeout); !s) {
        return std::unexpected(s.error());
    }
    if (closed_.load()) {
        gate_.exitRead();
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    auto tx = std::make_shared<TxState>();
    tx->engine = shared_from_this();
    tx->write = false;
    tx->active = true;
    {
        std::lock_guard l(catalogMutex_);
        tx->id = committed_.lastCommittedTx;
    }
    return tx;
}

void Engine::endRead(TxState& tx) noexcept {
    if (tx.active && !tx.write) {
        tx.active = false;
        gate_.exitRead();
    }
}

Result<std::shared_ptr<TxState>> Engine::beginWrite(std::chrono::milliseconds timeout) {
    if (closed_.load()) {
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    if (options_.readOnly) {
        return makeError(ErrorCode::ReadOnly, "database is open read-only");
    }
    if (failed_.load()) {
        return makeError(ErrorCode::IoError, "database is in a failed state after an I/O error (" + failureMessage() +
                                                 "); reopen it to recover");
    }
    if (auto s = writer_.acquire(timeout); !s) {
        return std::unexpected(s.error());
    }
    if (closed_.load()) {
        writer_.release();
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    auto tx = std::make_shared<TxState>();
    tx->engine = shared_from_this();
    tx->write = true;
    tx->active = true;
    {
        std::lock_guard l(catalogMutex_);
        tx->header = committed_;
    }
    tx->id = tx->header.lastCommittedTx + 1;
    return tx;
}

void Engine::rollback(TxState& tx) noexcept {
    if (!tx.active || !tx.write) {
        return;
    }
    tx.active = false;
    tx.dirty.clear();
    tx.collections.clear();
    tx.dirtyBytes = 0;
    ++rollbacks_;
    writer_.release();
}

Status Engine::applyCatalog(TxState& tx, PageContext& ctx) {
    if (tx.collections.empty()) {
        return {};
    }
    TreeHandle catalog{tx.header.catalogRoot, 0};
    std::map<u64, CollectionDescriptor> committed;
    {
        std::lock_guard l(catalogMutex_);
        committed = collections_;
    }
    // 먼저 지우고 (삭제 · 이름 바뀜), 그다음 넣는다 — 이름을 맞바꾸는 경우도 맞게 처리된다
    for (const auto& [id, d] : tx.collections) {
        auto old = committed.find(id);
        if (old != committed.end() && (!d || d->name != old->second.name)) {
            auto e = BTree::erase(ctx, catalog, old->second.name);
            if (!e) {
                return std::unexpected(e.error());
            }
        }
    }
    for (const auto& [id, d] : tx.collections) {
        if (d) {
            auto p = BTree::put(ctx, catalog, d->name, encodeDescriptor(*d), false, PutMode::Upsert);
            if (!p) {
                return std::unexpected(p.error());
            }
        }
    }
    tx.header.catalogRoot = catalog.root;
    // 컬렉션 수
    u64 count = committed.size();
    for (const auto& [id, d] : tx.collections) {
        const bool was = committed.contains(id);
        if (was && !d) {
            --count;
        } else if (!was && d) {
            ++count;
        }
    }
    tx.header.collectionCount = count;
    return {};
}

Status Engine::commit(TxState& tx) {
    if (auto s = checkTx(tx, true); !s) {
        if (s.error().code == ErrorCode::TransactionFailed) {
            rollback(tx);
        }
        return s;
    }
    if (failed_.load()) {
        rollback(tx);
        return makeError(ErrorCode::IoError, "database is in a failed state (" + failureMessage() + "); reopen it to recover");
    }
    if (tx.dirty.empty() && tx.collections.empty()) {
        // 바뀐 것이 없다 — 기록할 것도 없다
        tx.active = false;
        writer_.release();
        return {};
    }
    const auto timeout = options_.lockTimeout;
    {
        WriteContext ctx(*this, tx);
        if (auto s = applyCatalog(tx, ctx); !s) {
            tx.failed = true;
            rollback(tx);
            return s;
        }
    }
    tx.header.lastCommittedTx = tx.id;
    if (tx.usedCompression) {
        tx.header.requiredFeatures |= kFeatureValueCompression;
    }
    auto page0 = std::make_shared<PageBuf>(pageSize());
    writeFileHeader(tx.header, *page0);
    tx.dirty.erase(kHeaderPageId);
    std::vector<std::pair<PageId, const PageBuf*>> pages;
    pages.reserve(tx.dirty.size() + 1);
    pages.emplace_back(kHeaderPageId, page0.get());
    for (auto& [id, buf] : tx.dirty) {
        finalizePage(*buf, id, tx.id);
        pages.emplace_back(id, buf.get());
    }
    std::sort(pages.begin(), pages.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    // 공개 단계: 읽기 트랜잭션이 끝나기를 기다린다. 시간이 지나면 트랜잭션은 그대로 (다시 commit 할 수 있다)
    if (auto s = gate_.beginInstall(timeout); !s) {
        return s;
    }
    u64 lsn = 0;
    if (wal_) {
        std::lock_guard wl(walMutex_);
        auto appended = wal_->appendTransaction(tx.id, pages);
        Status synced;
        if (appended && options_.durability == Durability::Full) {
            synced = wal_->sync();
        }
        if (!appended || !synced) {
            const Error err = appended ? synced.error() : appended.error();
            setFailed(err.describe());
            gate_.endInstall();
            rollback(tx);
            return makeError(err.code,
                             "commit could not be made durable (" + err.message +
                                 "); the database refuses further writes — reopen it to let recovery decide",
                             err.context, err.systemCode);
        }
        lsn = *appended;
    }
    // 설치: 커밋된 새 페이지 버전을 버퍼 풀에 넣는다
    bool installFailed = false;
    std::string installError;
    if (auto s = pool_->installCommitted(kHeaderPageId, page0, lsn); !s) {
        installFailed = true;
        installError = s.error().describe();
    }
    for (auto& [id, buf] : tx.dirty) {
        if (auto s = pool_->installCommitted(id, std::move(buf), lsn); !s && !installFailed) {
            installFailed = true;
            installError = s.error().describe();
        }
    }
    {
        std::lock_guard l(catalogMutex_);
        for (auto& [id, d] : tx.collections) {
            if (d) {
                collections_[id] = std::move(*d);
            } else {
                collections_.erase(id);
            }
        }
        committed_ = tx.header;
    }
    gate_.endInstall();
    if (installFailed) {
        // 커밋은 WAL 에 영속화됐다 — 데이터 파일 쓰기 (교체) 실패만 남았다. 이후 쓰기를 막는다
        setFailed(installError);
    }
    ++commits_;
    tx.active = false;
    tx.dirty.clear();
    tx.collections.clear();
    testing::crashPoint("commit.after_install");
    if (wal_ && !failed_.load() && options_.walCheckpointSize != 0 && wal_->size() > options_.walCheckpointSize) {
        (void)checkpointLocked(); // 실패해도 커밋은 끝났다 — 다음 커밋 · close 에서 다시 시도한다
    }
    writer_.release();
    return {};
}

// ===================================================================================== 카탈로그

Result<std::optional<CollectionDescriptor>> Engine::findCollection(const TxState& tx, std::string_view name) {
    if (tx.write) {
        // 트랜잭션에서 바뀐 것 먼저
        for (const auto& [id, d] : tx.collections) {
            if (d && d->name == name) {
                return std::optional<CollectionDescriptor>(*d);
            }
        }
    }
    std::lock_guard l(catalogMutex_);
    for (const auto& [id, d] : collections_) {
        if (d.name == name) {
            if (tx.write) {
                if (auto it = tx.collections.find(id); it != tx.collections.end()) {
                    continue; // 이 트랜잭션에서 지웠거나 이름을 바꿨다
                }
            }
            return std::optional<CollectionDescriptor>(d);
        }
    }
    return std::optional<CollectionDescriptor>{};
}

Result<CollectionDescriptor> Engine::collectionById(const TxState& tx, u64 id) {
    if (tx.write) {
        if (auto it = tx.collections.find(id); it != tx.collections.end()) {
            if (!it->second) {
                return makeError(ErrorCode::NotFound, "collection was dropped");
            }
            return *it->second;
        }
    }
    std::lock_guard l(catalogMutex_);
    auto it = collections_.find(id);
    if (it == collections_.end()) {
        return makeError(ErrorCode::NotFound, "collection does not exist (dropped or not committed)");
    }
    return it->second;
}

Result<std::vector<CollectionDescriptor>> Engine::listCollections(const TxState& tx) {
    std::map<std::string, CollectionDescriptor> byName;
    {
        std::lock_guard l(catalogMutex_);
        for (const auto& [id, d] : collections_) {
            if (tx.write && tx.collections.contains(id)) {
                continue;
            }
            byName.emplace(d.name, d);
        }
    }
    if (tx.write) {
        for (const auto& [id, d] : tx.collections) {
            if (d) {
                byName.emplace(d->name, *d);
            }
        }
    }
    std::vector<CollectionDescriptor> out;
    out.reserve(byName.size());
    for (auto& [n, d] : byName) {
        out.push_back(std::move(d));
    }
    return out;
}

void Engine::updateCollection(TxState& tx, const CollectionDescriptor& d) { tx.collections[d.id] = d; }

Result<CollectionDescriptor> Engine::createCollection(TxState& tx, std::string_view name,
                                                      const CollectionOptions& options) {
    if (auto s = checkTx(tx, true); !s) {
        return std::unexpected(s.error());
    }
    if (auto s = validateCollectionName(name); !s) {
        return std::unexpected(s.error());
    }
    if (!isCompressionSupported(options.compression)) {
        return makeError(ErrorCode::UnsupportedFeature,
                         std::string("value compression '") + std::string(valueCompressionName(options.compression)) +
                             "' is not available in this build");
    }
    auto existing = findCollection(tx, name);
    if (!existing) {
        return std::unexpected(existing.error());
    }
    if (*existing) {
        return makeError(ErrorCode::AlreadyExists, "collection already exists", std::string(name));
    }
    auto all = listCollections(tx);
    if (!all) {
        return std::unexpected(all.error());
    }
    if (all->size() >= options_.limits.maxCollectionCount) {
        return makeError(ErrorCode::LimitExceeded, "limits.maxCollectionCount reached");
    }
    WriteContext ctx(*this, tx);
    CollectionDescriptor d;
    d.id = tx.header.nextCollectionId++;
    d.name.assign(name);
    d.options = options;
    d.createdTx = tx.id;
    auto root = BTree::create(ctx, d.id);
    if (!root) {
        tx.failed = true;
        return std::unexpected(root.error());
    }
    d.root = *root;
    tx.collections[d.id] = d;
    ++tx.modifications;
    return d;
}

Status Engine::dropCollection(TxState& tx, std::string_view name) {
    if (auto s = checkTx(tx, true); !s) {
        return s;
    }
    auto found = findCollection(tx, name);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (!*found) {
        return makeError(ErrorCode::NotFound, "collection does not exist", std::string(name));
    }
    WriteContext ctx(*this, tx);
    if (auto s = BTree::destroy(ctx, TreeHandle{(*found)->root, (*found)->id}); !s) {
        tx.failed = true;
        return s;
    }
    tx.collections[(*found)->id] = std::nullopt;
    ++tx.modifications;
    return {};
}

Status Engine::renameCollection(TxState& tx, std::string_view from, std::string_view to) {
    if (auto s = checkTx(tx, true); !s) {
        return s;
    }
    if (auto s = validateCollectionName(to); !s) {
        return s;
    }
    auto src = findCollection(tx, from);
    if (!src) {
        return std::unexpected(src.error());
    }
    if (!*src) {
        return makeError(ErrorCode::NotFound, "collection does not exist", std::string(from));
    }
    if (from == to) {
        return {};
    }
    auto dst = findCollection(tx, to);
    if (!dst) {
        return std::unexpected(dst.error());
    }
    if (*dst) {
        return makeError(ErrorCode::AlreadyExists, "a collection with the new name already exists", std::string(to));
    }
    CollectionDescriptor d = **src;
    d.name.assign(to);
    tx.collections[d.id] = d;
    ++tx.modifications;
    return {};
}

// ===================================================================================== 유지보수

Status Engine::writeHeaderPage(const FileHeader& h) {
    auto page0 = std::make_shared<PageBuf>(pageSize());
    writeFileHeader(h, *page0);
    if (auto s = dataFile_->writeAt(0, *page0); !s) {
        return s;
    }
    pool_->installClean(kHeaderPageId, page0);
    return {};
}

Status Engine::checkpointLocked() {
    if (options_.readOnly) {
        return makeError(ErrorCode::ReadOnly, "database is open read-only");
    }
    if (failed_.load()) {
        return makeError(ErrorCode::IoError, "database is in a failed state (" + failureMessage() + ")");
    }
    if (!wal_) {
        // WAL 없음 (메모리 데이터베이스): 페이지를 저장 파일에 내려 둔다
        if (auto s = pool_->flushAll(); !s) {
            return s;
        }
        return dataFile_->sync();
    }
    {
        std::lock_guard wl(walMutex_);
        if (wal_->size() <= kWalHeaderSize && pool_->dirtyCount() == 0) {
            return {};
        }
        // WAL 규칙: 데이터 페이지보다 WAL 이 먼저 영속화된다
        if (auto s = wal_->sync(); !s) {
            setFailed(s.error().describe());
            return s;
        }
    }
    testing::crashPoint("checkpoint.before_flush");
    // 1. 커밋된 모든 페이지 (헤더 포함 — 아직 이전 세대 값) 를 쓰고 동기화
    if (auto s = pool_->flushAll(); !s) {
        return s;
    }
    if (auto s = dataFile_->sync(); !s) {
        return s;
    }
    testing::crashPoint("checkpoint.after_flush_sync");
    // 2. 새 세대를 적은 헤더를 마지막에 쓰고 동기화 — 여기서 끊기면 헤더가 손상되거나 이전 세대: WAL 로 복구된다
    FileHeader next;
    {
        std::lock_guard l(catalogMutex_);
        next = committed_;
    }
    next.walGeneration += 1;
    next.checkpointLsn = wal_->nextLsn() - 1;
    if (auto s = writeHeaderPage(next); !s) {
        return s;
    }
    if (auto s = dataFile_->sync(); !s) {
        return s;
    }
    testing::crashPoint("checkpoint.after_header_sync");
    // 3. WAL 을 새 세대로 비운다. 실패하면 디스크의 WAL 세대를 알 수 없으므로 실패 상태로
    {
        std::lock_guard wl(walMutex_);
        if (auto s = wal_->reset(next.walGeneration, next.checkpointLsn + 1); !s) {
            setFailed(s.error().describe());
            return s;
        }
    }
    testing::crashPoint("checkpoint.after_wal_reset");
    {
        std::lock_guard l(catalogMutex_);
        committed_.walGeneration = next.walGeneration;
        committed_.checkpointLsn = next.checkpointLsn;
    }
    ++checkpoints_;
    return {};
}

Status Engine::checkpoint() {
    if (closed_.load()) {
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    if (options_.readOnly) {
        return makeError(ErrorCode::ReadOnly, "database is open read-only");
    }
    if (auto s = writer_.acquire(options_.lockTimeout); !s) {
        return s;
    }
    auto r = guarded([&] { return checkpointLocked(); });
    writer_.release();
    return r;
}

Status Engine::sync() {
    if (closed_.load()) {
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    if (!wal_) {
        return {};
    }
    std::lock_guard wl(walMutex_);
    return wal_->sync();
}

Result<DatabaseInfo> Engine::info() {
    if (closed_.load()) {
        return makeError(ErrorCode::InvalidState, "database is closed");
    }
    DatabaseInfo i;
    FileHeader h;
    {
        std::lock_guard l(catalogMutex_);
        h = committed_;
    }
    i.path = inMemory_ ? std::string("<memory>") : os::displayPath(path_);
    axiontela::Uuid u;
    std::memcpy(u.bytes.data(), h.databaseId.data(), 16);
    i.databaseId = u.toString();
    i.formatVersion = h.formatVersion;
    i.minReaderVersion = h.minReaderVersion;
    i.pageSize = h.pageSize;
    i.pageCount = h.pageCount;
    i.freePageCount = h.freePageCount;
    if (auto s = dataFile_->size(); s) {
        i.fileSize = *s;
    }
    if (wal_) {
        std::lock_guard wl(walMutex_);
        i.walSize = wal_->size();
    }
    i.lastCommittedTransaction = h.lastCommittedTx;
    i.walGeneration = h.walGeneration;
    i.collectionCount = h.collectionCount;
    i.requiredFeatures = h.requiredFeatures;
    i.createdUnixMs = h.createdUnixMs;
    i.readOnly = options_.readOnly;
    i.inMemory = inMemory_;
    i.failed = failed_.load();
    i.durability = options_.durability;
    i.journal = wal_ ? JournalMode::Wal : JournalMode::None;
    return i;
}

Result<DatabaseStatistics> Engine::statistics(bool includeCollections) {
    auto inf = info();
    if (!inf) {
        return std::unexpected(inf.error());
    }
    DatabaseStatistics s;
    s.info = std::move(*inf);
    s.cache = pool_->statistics();
    s.commits = commits_.load();
    s.rollbacks = rollbacks_.load();
    s.checkpoints = checkpoints_.load();
    s.pagesRead = pool_->pagesRead();
    s.pagesWritten = pool_->pagesWritten();
    s.recoveredTransactions = recovery_.transactionsApplied;
    if (wal_) {
        std::lock_guard wl(walMutex_);
        s.walBytesWritten = wal_->bytesWritten();
    }
    if (!includeCollections) {
        return s;
    }
    auto tx = beginRead(options_.lockTimeout);
    if (!tx) {
        return std::unexpected(tx.error());
    }
    auto ctx = context(**tx);
    auto list = listCollections(**tx);
    if (!list) {
        return std::unexpected(list.error());
    }
    for (const auto& d : *list) {
        auto st = BTree::statistics(*ctx, TreeHandle{d.root, d.id});
        if (!st) {
            return std::unexpected(st.error());
        }
        CollectionStatistics c;
        c.name = d.name;
        c.id = d.id;
        c.recordCount = d.count;
        c.treeHeight = st->height;
        c.leafPages = st->leafPages;
        c.internalPages = st->internalPages;
        c.overflowPages = st->overflowPages;
        c.keyBytes = st->keyBytes;
        c.storedValueBytes = st->storedBytes;
        s.collections.push_back(std::move(c));
    }
    return s;
}

Result<IntegrityReport> Engine::verify(const VerifyOptions& options) {
    auto txr = beginRead(options_.lockTimeout);
    if (!txr) {
        return std::unexpected(txr.error());
    }
    auto& tx = **txr;
    FileHeader h;
    std::map<u64, CollectionDescriptor> cached;
    {
        std::lock_guard l(catalogMutex_);
        h = committed_;
        cached = collections_;
    }
    ReadContext ctx(*this, h.pageCount);
    IntegrityReport report;
    std::vector<u8> owners;
    if (options.checkPageAccounting) {
        owners.assign(static_cast<usize>(h.pageCount), 0);
        owners[0] = 1;
    }
    auto add = [&](ErrorCode code, u64 page, std::string collection, std::string message) {
        if (report.issues.size() < options.maxIssues) {
            report.issues.push_back(IntegrityIssue{code, page, std::move(collection), std::move(message)});
        }
    };

    // 1. 카탈로그 트리
    BTree::VerifyContext vc;
    vc.issues = &report.issues;
    vc.pageOwnerMap = options.checkPageAccounting ? &owners : nullptr;
    vc.maxIssues = options.maxIssues;
    vc.readValues = options.readValues;
    vc.collection = "<catalog>";
    auto catStats = BTree::verify(ctx, TreeHandle{h.catalogRoot, 0}, vc);
    if (!catStats) {
        return std::unexpected(catStats.error());
    }
    // 2. 카탈로그 항목 (커서로 직접 읽어 캐시와 비교)
    std::vector<CollectionDescriptor> onDisk;
    {
        auto pos = BTree::first(ctx, TreeHandle{h.catalogRoot, 0});
        if (!pos) {
            add(pos.error().code, 0, "<catalog>", pos.error().message);
        } else if (*pos) {
            LeafPosition p = std::move(**pos);
            for (u64 guard = 0; guard <= h.pageCount * 64; ++guard) {
                auto v = BTree::view(p);
                if (!v) {
                    break;
                }
                FoundValue fv;
                fv.page = p.page;
                fv.flags = v->flags(p.index);
                fv.storedSize = v->storedSize(p.index);
                if (fv.flags & kCellOverflow) {
                    fv.overflow = v->overflowPage(p.index);
                } else {
                    fv.inlineValue = v->inlineValue(p.index);
                }
                std::string value;
                const std::string name(v->key(p.index));
                if (auto rs = BTree::readStored(ctx, fv, 0, value); !rs) {
                    add(rs.error().code, p.id, name, "catalog value: " + rs.error().message);
                } else if (auto d = decodeDescriptor(name, value); !d) {
                    add(d.error().code, p.id, name, d.error().message);
                } else {
                    onDisk.push_back(std::move(*d));
                }
                auto n = BTree::next(ctx, p, 0);
                if (!n || !*n) {
                    break;
                }
            }
        }
    }
    std::set<u64> ids;
    for (const auto& d : onDisk) {
        if (auto s = validateCollectionName(d.name); !s) {
            add(ErrorCode::Corrupted, 0, d.name, "invalid collection name in catalog");
        }
        if (!ids.insert(d.id).second || d.id >= h.nextCollectionId) {
            add(ErrorCode::Corrupted, 0, d.name, "duplicate or out-of-range collection id");
        }
        auto c = cached.find(d.id);
        if (c == cached.end() || c->second.name != d.name || c->second.root != d.root || c->second.count != d.count) {
            add(ErrorCode::Corrupted, 0, d.name, "catalog entry differs from the loaded catalog");
        }
    }
    if (onDisk.size() != h.collectionCount) {
        add(ErrorCode::Corrupted, 0, "<catalog>", "header collection count does not match the catalog");
    }
    // 3. 컬렉션 트리
    for (const auto& d : onDisk) {
        if (report.issues.size() >= options.maxIssues) {
            break;
        }
        vc.collection = d.name;
        auto st = BTree::verify(ctx, TreeHandle{d.root, d.id}, vc);
        if (!st) {
            return std::unexpected(st.error());
        }
        ++report.collectionsChecked;
        report.recordsChecked += st->records;
        if (st->records != d.count) {
            add(ErrorCode::Corrupted, d.root, d.name,
                "record count mismatch (descriptor " + std::to_string(d.count) + ", tree " +
                    std::to_string(st->records) + ")");
        }
    }
    // 4. Free List
    {
        PageId id = h.freeListHead;
        u64 n = 0;
        while (id != kNullPage && n <= h.pageCount) {
            if (id >= h.pageCount) {
                add(ErrorCode::Corrupted, id, "<freelist>", "free list entry out of range");
                break;
            }
            if (options.checkPageAccounting) {
                if (owners[static_cast<usize>(id)] != 0) {
                    add(ErrorCode::Corrupted, id, "<freelist>", "free page is also in use (or free list cycle)");
                    break;
                }
                owners[static_cast<usize>(id)] = 1;
            }
            auto page = ctx.read(id);
            if (!page) {
                add(page.error().code, id, "<freelist>", page.error().message);
                break;
            }
            if (pageTypeOf(**page) != PageType::Free) {
                add(ErrorCode::Corrupted, id, "<freelist>", "free list entry is not a free page");
                break;
            }
            ++n;
            id = loadU64((*page)->data() + kFreeNextOffset);
        }
        report.freePages = n;
        if (n != h.freePageCount) {
            add(ErrorCode::Corrupted, 0, "<freelist>",
                "free page count mismatch (header " + std::to_string(h.freePageCount) + ", list " + std::to_string(n) +
                    ")");
        }
    }
    // 5. 페이지 회계
    if (options.checkPageAccounting) {
        for (usize i = 0; i < owners.size(); ++i) {
            if (owners[i] == 0) {
                ++report.unreferencedPages;
            }
        }
        if (report.unreferencedPages != 0) {
            add(ErrorCode::Corrupted, 0, "", std::to_string(report.unreferencedPages) +
                                                 " page(s) are not referenced by any tree or the free list");
        }
    }
    // 6. 디스크의 모든 페이지 체크섬 (버퍼 풀에 더 새 버전이 있는 페이지는 건너뛴다)
    {
        PageBuf buf(h.pageSize);
        for (PageId id = 1; id < h.pageCount && report.issues.size() < options.maxIssues; ++id) {
            if (pool_->peekDirty(id)) {
                ++report.pagesChecked;
                continue;
            }
            auto n = dataFile_->readAt(id * h.pageSize, buf);
            if (!n) {
                return std::unexpected(n.error());
            }
            if (*n != h.pageSize) {
                add(ErrorCode::Corrupted, id, "", "page lies beyond the end of the database file");
                continue;
            }
            if (auto v = verifyPage(buf, id); !v) {
                add(v.error().code, id, "", v.error().message);
            }
            ++report.pagesChecked;
        }
        ++report.pagesChecked; // 헤더
    }
    endRead(tx);
    report.ok = report.issues.empty();
    return report;
}

Status Engine::writeSnapshot(TxState& readTx, StorageFile& target, u64& pagesOut, u64& lastTxOut) {
    if (auto s = checkTx(readTx, false); !s) {
        return s;
    }
    FileHeader h;
    {
        std::lock_guard l(catalogMutex_);
        h = committed_;
    }
    const u32 ps = h.pageSize;
    // 헤더: WAL 없이 완결된 파일 — 새 WAL 세대 1 부터
    FileHeader bh = h;
    bh.walGeneration = 1;
    bh.checkpointLsn = 0;
    PageBuf page0(ps);
    writeFileHeader(bh, page0);
    if (auto s = target.writeAt(0, page0); !s) {
        return s;
    }
    constexpr u64 kBatch = 64;
    PageBuf batch(static_cast<usize>(kBatch * ps));
    PageBuf one(ps);
    for (PageId start = 1; start < h.pageCount; start += kBatch) {
        const u64 n = std::min<u64>(kBatch, h.pageCount - start);
        for (u64 k = 0; k < n; ++k) {
            const PageId id = start + k;
            ByteSpan dst(batch.data() + k * ps, ps);
            if (auto dirty = pool_->peekDirty(id)) {
                std::memcpy(dst.data(), dirty->data(), ps);
                continue;
            }
            auto r = dataFile_->readAt(id * ps, dst);
            if (!r) {
                return std::unexpected(r.error());
            }
            if (*r != ps) {
                return corrupted("page lies beyond the end of the database file", pageContext(id));
            }
            if (auto v = verifyPage(dst, id); !v) {
                return v; // 손상된 페이지를 백업에 조용히 담지 않는다
            }
        }
        if (auto s = target.writeAt(start * ps, ConstByteSpan(batch.data(), static_cast<usize>(n * ps))); !s) {
            return s;
        }
    }
    if (auto s = target.sync(); !s) {
        return s;
    }
    pagesOut = h.pageCount;
    lastTxOut = h.lastCommittedTx;
    return {};
}

// ===================================================================================== 닫기

void Engine::releaseFiles() noexcept {
    pool_.reset();
    wal_.reset();
    walFile_.reset();
    dataFile_.reset();
    lock_.reset();
}

Status Engine::close() {
    if (closed_.load()) {
        return {};
    }
    if (auto s = writer_.acquire(options_.lockTimeout); !s) {
        return makeError(ErrorCode::Busy, "cannot close: a write transaction is still active");
    }
    if (auto s = gate_.beginInstall(options_.lockTimeout); !s) {
        writer_.release();
        return makeError(ErrorCode::Busy, "cannot close: read transactions are still active");
    }
    Status result;
    if (!options_.readOnly && !failed_.load() && options_.checkpointOnClose && wal_ && pool_) {
        result = guarded([&] { return checkpointLocked(); });
    } else if (wal_ && !options_.readOnly && !failed_.load()) {
        std::lock_guard wl(walMutex_);
        result = wal_->sync();
    }
    closed_.store(true);
    releaseFiles();
    gate_.endInstall();
    writer_.release();
    return result;
}

} // namespace datoryta::detail
