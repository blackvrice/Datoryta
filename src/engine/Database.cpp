// Database 공개 객체 — detail::Engine 위의 얇은 층. docs/StorageEngine.md

#include <datoryta/database/Database.hpp>

#include "core/Internal.hpp"
#include "engine/Engine.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace {

const std::filesystem::path& emptyPath() {
    static const std::filesystem::path p;
    return p;
}

std::unexpected<Error> notOpen() { return makeError(ErrorCode::InvalidState, "database is not open"); }

std::vector<CollectionInfo> toInfos(const std::vector<detail::CollectionDescriptor>& ds) {
    std::vector<CollectionInfo> out;
    out.reserve(ds.size());
    for (const auto& d : ds) {
        out.push_back(CollectionInfo{d.name, d.id, d.count, d.options});
    }
    return out;
}

} // namespace

Result<Database> Database::open(const std::filesystem::path& path, const DatabaseOptions& options) {
    auto e = detail::Engine::open(path, options, false);
    if (!e) {
        return std::unexpected(e.error());
    }
    return Database(std::move(*e));
}

Result<Database> Database::create(const std::filesystem::path& path, DatabaseOptions options) {
    options.mode = OpenMode::CreateNew;
    return open(path, options);
}

Result<Database> Database::openInMemory(DatabaseOptions options) {
    if (!options.backend) {
        options.backend = createMemoryStorage();
        options.journal = JournalMode::None;
    }
    options.mode = OpenMode::CreateNew;
    options.readOnly = false;
    auto e = detail::Engine::open("memory.daty", options, true);
    if (!e) {
        return std::unexpected(e.error());
    }
    return Database(std::move(*e));
}

Database::Database() noexcept = default;
Database::Database(std::shared_ptr<detail::Engine> engine) noexcept : engine_(std::move(engine)) {}
Database::Database(Database&&) noexcept = default;
Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        if (engine_) {
            (void)engine_->close();
        }
        engine_ = std::move(other.engine_);
    }
    return *this;
}
Database::~Database() {
    if (engine_) {
        (void)engine_->close();
    }
}

bool Database::isOpen() const noexcept { return engine_ && engine_->isOpen(); }
bool Database::isReadOnly() const noexcept { return engine_ && engine_->readOnly(); }
const std::filesystem::path& Database::path() const noexcept { return engine_ ? engine_->path() : emptyPath(); }

Status Database::close() {
    if (!engine_) {
        return {};
    }
    return detail::guarded([&]() -> Status { return engine_->close(); });
}

Result<WriteTransaction> Database::beginWrite(const TransactionOptions& options) {
    if (!engine_) {
        return notOpen();
    }
    return detail::guarded([&]() -> Result<WriteTransaction> {
        auto tx = engine_->beginWrite(engine_->timeoutOf(options));
        if (!tx) {
            return std::unexpected(tx.error());
        }
        return WriteTransaction(std::move(*tx));
    });
}

Result<ReadTransaction> Database::beginRead(const TransactionOptions& options) {
    if (!engine_) {
        return notOpen();
    }
    return detail::guarded([&]() -> Result<ReadTransaction> {
        auto tx = engine_->beginRead(engine_->timeoutOf(options));
        if (!tx) {
            return std::unexpected(tx.error());
        }
        return ReadTransaction(std::move(*tx));
    });
}

// ---- 컬렉션 ----

Result<Collection> Database::createCollection(WriteTransaction& tx, std::string_view name,
                                              const CollectionOptions& options) {
    if (!engine_) {
        return notOpen();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Result<Collection> {
        auto d = engine_->createCollection(*tx.state(), name, options);
        if (!d) {
            return std::unexpected(d.error());
        }
        return Collection(engine_, d->id, d->name);
    });
}

Result<Collection> Database::createCollection(std::string_view name, const CollectionOptions& options) {
    auto tx = beginWrite();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    auto c = createCollection(*tx, name, options);
    if (!c) {
        return c;
    }
    if (auto s = tx->commit(); !s) {
        return std::unexpected(s.error());
    }
    return c;
}

Result<Collection> Database::openCollection(const Transaction& tx, std::string_view name) {
    if (!engine_) {
        return notOpen();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Result<Collection> {
        if (auto s = engine_->checkTx(*tx.state(), false); !s) {
            return std::unexpected(s.error());
        }
        auto d = engine_->findCollection(*tx.state(), name);
        if (!d) {
            return std::unexpected(d.error());
        }
        if (!*d) {
            return makeError(ErrorCode::NotFound, "collection does not exist", std::string(name));
        }
        return Collection(engine_, (*d)->id, (*d)->name);
    });
}

Result<Collection> Database::openCollection(std::string_view name) {
    auto tx = beginRead();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    return openCollection(*tx, name);
}

Result<Collection> Database::openOrCreateCollection(WriteTransaction& tx, std::string_view name,
                                                    const CollectionOptions& options) {
    auto c = openCollection(tx, name);
    if (c || c.error().code != ErrorCode::NotFound) {
        return c;
    }
    return createCollection(tx, name, options);
}

Result<Collection> Database::openOrCreateCollection(std::string_view name, const CollectionOptions& options) {
    if (!engine_) {
        return notOpen();
    }
    // 이미 있으면 쓰기 잠금 없이 연다 (읽기 전용 데이터베이스에서도 된다)
    {
        auto c = openCollection(name);
        if (c || c.error().code != ErrorCode::NotFound) {
            return c;
        }
    }
    auto tx = beginWrite();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    auto c = openOrCreateCollection(*tx, name, options);
    if (!c) {
        return c;
    }
    if (auto s = tx->commit(); !s) {
        return std::unexpected(s.error());
    }
    return c;
}

Status Database::dropCollection(WriteTransaction& tx, std::string_view name) {
    if (!engine_) {
        return notOpen();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Status { return engine_->dropCollection(*tx.state(), name); });
}

Status Database::dropCollection(std::string_view name) {
    auto tx = beginWrite();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    if (auto s = dropCollection(*tx, name); !s) {
        return s;
    }
    return tx->commit();
}

Status Database::renameCollection(WriteTransaction& tx, std::string_view from, std::string_view to) {
    if (!engine_) {
        return notOpen();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Status { return engine_->renameCollection(*tx.state(), from, to); });
}

Status Database::renameCollection(std::string_view from, std::string_view to) {
    auto tx = beginWrite();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    if (auto s = renameCollection(*tx, from, to); !s) {
        return s;
    }
    return tx->commit();
}

Result<std::vector<CollectionInfo>> Database::listCollections(const Transaction& tx) {
    if (!engine_) {
        return notOpen();
    }
    if (!tx.state()) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Result<std::vector<CollectionInfo>> {
        if (auto s = engine_->checkTx(*tx.state(), false); !s) {
            return std::unexpected(s.error());
        }
        auto list = engine_->listCollections(*tx.state());
        if (!list) {
            return std::unexpected(list.error());
        }
        return toInfos(*list);
    });
}

Result<std::vector<CollectionInfo>> Database::listCollections() {
    auto tx = beginRead();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    return listCollections(*tx);
}

// ---- 유지보수 ----

Status Database::checkpoint() {
    if (!engine_) {
        return notOpen();
    }
    return detail::guarded([&]() -> Status { return engine_->checkpoint(); });
}

Status Database::sync() {
    if (!engine_) {
        return notOpen();
    }
    return detail::guarded([&]() -> Status { return engine_->sync(); });
}

Result<DatabaseInfo> Database::info() {
    if (!engine_) {
        return notOpen();
    }
    return detail::guarded([&]() -> Result<DatabaseInfo> { return engine_->info(); });
}

Result<DatabaseStatistics> Database::statistics(bool includeCollections) {
    if (!engine_) {
        return notOpen();
    }
    return detail::guarded([&]() -> Result<DatabaseStatistics> { return engine_->statistics(includeCollections); });
}

Result<IntegrityReport> Database::verify(const VerifyOptions& options) {
    if (!engine_) {
        return notOpen();
    }
    return detail::guarded([&]() -> Result<IntegrityReport> { return engine_->verify(options); });
}

RecoveryReport Database::recoveryReport() const { return engine_ ? engine_->recoveryReport() : RecoveryReport{}; }

} // namespace datoryta
