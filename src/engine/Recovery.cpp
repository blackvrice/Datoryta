// 열기 · 만들기 · 복구. docs/Recovery.md
//
// 열기 순서: (만들기) → 파일 잠금 → 데이터 파일 → 헤더 · WAL 헤더 확인 → WAL 재생 (필요하면) → 버퍼 풀 → 카탈로그.
// 재생 순서 (체크포인트와 같다):
//   1. WAL 의 커밋된 페이지 이미지를 데이터 파일에 쓴다 (헤더 이미지 포함 — 세대 W)
//   2. 데이터 파일 동기화
//   3. 세대 W+1 을 적은 헤더를 쓰고 동기화
//   4. WAL 을 세대 W+1 로 비운다
// 어느 단계에서 끊겨도 다시 열면 같은 결과가 된다 (이미지는 멱등, 세대 비교로 중복 적용을 막는다).

#include "engine/Engine.hpp"

#include "core/Internal.hpp"
#include "core/TestHooks.hpp"
#include "record/ValueCodec.hpp"
#include "storage/OsFile.hpp"

#include <chrono>
#include <cstring>
#include <random>

#include <axiontela/utility/Uuid.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

namespace {

std::filesystem::path withSuffix(const std::filesystem::path& p, std::string_view suffix) {
    auto s = p.native();
    s += std::filesystem::path(suffix).native();
    return std::filesystem::path(std::move(s));
}

std::string randomHex() {
    std::random_device rd;
    std::mt19937_64 g((static_cast<u64>(rd()) << 32) ^ rd() ^
                      static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count()));
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s(12, '0');
    u64 v = g();
    for (auto& c : s) {
        c = kHex[v & 15];
        v >>= 4;
    }
    return s;
}

Status validateOptions(const DatabaseOptions& o, bool persistent) {
    if (!isSupportedPageSize(o.pageSize)) {
        return makeError(ErrorCode::InvalidArgument,
                         "unsupported page size " + std::to_string(o.pageSize) +
                             " (supported: 4096, 8192, 16384, 32768, 65536)");
    }
    if (o.journal == JournalMode::None && persistent) {
        return makeError(ErrorCode::InvalidArgument,
                         "JournalMode::None is only allowed with a non-persistent (memory) backend");
    }
    if (o.journal != JournalMode::Wal && o.journal != JournalMode::None) {
        return makeError(ErrorCode::InvalidArgument, "unknown journal mode");
    }
    if (o.durability != Durability::Full && o.durability != Durability::NoSync) {
        return makeError(ErrorCode::InvalidArgument, "unknown durability mode");
    }
    if (o.cacheSize > o.limits.maxCacheSize) {
        return makeError(ErrorCode::LimitExceeded, "cacheSize exceeds limits.maxCacheSize");
    }
    const auto& l = o.limits;
    if (l.maxKeySize == 0 || l.maxTraversalDepth < 4 || l.maxBatchSize == 0 || l.maxTransactionSize < 64 * kKiB ||
        l.maxCollectionCount == 0) {
        return makeError(ErrorCode::InvalidArgument, "DatabaseLimits has a zero or too small limit");
    }
    return {};
}

// 새 데이터베이스: 임시 파일에 헤더 · 빈 카탈로그 루트를 쓰고 동기화한 뒤 이름을 바꾼다 (덮어쓰지 않는다)
Status createDatabaseFile(StorageBackend& backend, const std::filesystem::path& path,
                          const std::filesystem::path& walPath, const DatabaseOptions& o) {
    auto walExists = backend.exists(walPath);
    if (!walExists) {
        return std::unexpected(walExists.error());
    }
    if (*walExists) {
        return makeError(ErrorCode::AlreadyExists,
                         "a WAL file exists without its database — move it away before creating a new database",
                         os::displayPath(walPath));
    }
    const auto tmp = withSuffix(path, ".creating-" + randomHex());
    {
        auto file = backend.openFile(tmp, FileOpenOptions{FileOpenMode::CreateNew, true});
        if (!file) {
            return std::unexpected(file.error());
        }
        FileHeader h;
        h.pageSize = o.pageSize;
        const auto id = axiontela::Uuid::generateV4();
        std::memcpy(h.databaseId.data(), id.bytes.data(), 16);
        h.pageCount = 2;
        h.catalogRoot = 1;
        h.nextCollectionId = 1;
        h.walGeneration = 1;
        h.checkpointLsn = 0;
        h.createdUnixMs = static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               std::chrono::system_clock::now().time_since_epoch())
                                               .count());
        PageBuf pages(static_cast<usize>(2) * o.pageSize);
        writeFileHeader(h, ByteSpan(pages.data(), o.pageSize));
        // 빈 카탈로그 루트 (리프, 소유자 0)
        ByteSpan root(pages.data() + o.pageSize, o.pageSize);
        initPage(root, 1, PageType::Leaf);
        finalizePage(root, 1, 0);
        Status s = (*file)->writeAt(0, pages);
        if (s) {
            s = (*file)->sync();
        }
        if (!s) {
            file->reset();
            (void)backend.remove(tmp);
            return s;
        }
    }
    if (auto s = backend.renameNoReplace(tmp, path); !s) {
        (void)backend.remove(tmp);
        return s;
    }
    return backend.syncDirectory(path.parent_path());
}

} // namespace

Result<std::shared_ptr<Engine>> Engine::open(const std::filesystem::path& path, const DatabaseOptions& options,
                                             bool inMemory) {
    return guarded([&]() -> Result<std::shared_ptr<Engine>> {
        auto e = std::make_shared<Engine>(path, options);
        e->inMemory_ = inMemory;
        e->backend_ = options.backend ? options.backend : (inMemory ? createMemoryStorage() : fileStorage());
        if (auto s = validateOptions(options, e->backend_->persistent()); !s) {
            return std::unexpected(s.error());
        }
        if (path.empty()) {
            return makeError(ErrorCode::InvalidArgument, "database path is empty");
        }
        e->walPath_ = withSuffix(path, "-wal");
        auto exists = e->backend_->exists(path);
        if (!exists) {
            return std::unexpected(exists.error());
        }
        if (!*exists) {
            if (options.mode == OpenMode::OpenExisting) {
                return makeError(ErrorCode::NotFound, "database does not exist", os::displayPath(path));
            }
            if (options.readOnly) {
                return makeError(ErrorCode::NotFound, "cannot create a database in read-only mode",
                                 os::displayPath(path));
            }
            auto c = createDatabaseFile(*e->backend_, path, e->walPath_, options);
            if (!c) {
                // 다른 프로세스가 같은 순간 만들었으면 (OpenOrCreate) 그 파일을 연다
                auto again = e->backend_->exists(path);
                const bool raced = c.error().code == ErrorCode::AlreadyExists && options.mode == OpenMode::OpenOrCreate &&
                                   again && *again;
                if (!raced) {
                    return std::unexpected(c.error());
                }
            }
        } else if (options.mode == OpenMode::CreateNew) {
            return makeError(ErrorCode::AlreadyExists, "database already exists", os::displayPath(path));
        }
        if (auto s = e->openFiles(inMemory); !s) {
            e->closed_.store(true);
            e->releaseFiles();
            return std::unexpected(s.error());
        }
        return e;
    });
}

Status Engine::openFiles(bool) {
    auto lock = backend_->lock(path_, options_.readOnly ? LockMode::Shared : LockMode::Exclusive, options_.lockTimeout);
    if (!lock) {
        return std::unexpected(lock.error());
    }
    lock_ = std::move(*lock);
    auto file = backend_->openFile(path_, FileOpenOptions{FileOpenMode::OpenExisting, !options_.readOnly});
    if (!file) {
        return std::unexpected(file.error());
    }
    dataFile_ = std::move(*file);
    if (auto s = recover(); !s) {
        return s;
    }
    return loadCatalog();
}

Status Engine::recover() {
    std::array<std::byte, kFileHeaderSize> hb{};
    auto n = dataFile_->readAt(0, hb);
    if (!n) {
        return std::unexpected(n.error());
    }
    auto header = (*n == kFileHeaderSize) ? parseFileHeader(hb)
                                          : Result<FileHeader>(makeError(ErrorCode::UnsupportedFormat,
                                                                         "file is too small to be a Datoryta database"));
    if (header && header->pageCount > options_.limits.maxDatabaseSize / header->pageSize) {
        return makeError(ErrorCode::LimitExceeded, "database is larger than limits.maxDatabaseSize");
    }
    const bool useWal = options_.journal == JournalMode::Wal;
    bool walExists = false;
    std::optional<WalHeaderInfo> walHeader;
    u64 walSize = 0;
    if (useWal) {
        auto we = backend_->exists(walPath_);
        if (!we) {
            return std::unexpected(we.error());
        }
        walExists = *we;
        if (walExists) {
            auto wf = backend_->openFile(walPath_, FileOpenOptions{FileOpenMode::OpenExisting, !options_.readOnly});
            if (!wf) {
                return std::unexpected(wf.error());
            }
            walFile_ = std::move(*wf);
            auto ws = walFile_->size();
            if (!ws) {
                return std::unexpected(ws.error());
            }
            walSize = *ws;
            std::array<std::byte, kWalHeaderSize> wb{};
            auto wn = walFile_->readAt(0, wb);
            if (!wn) {
                return std::unexpected(wn.error());
            }
            if (*wn == kWalHeaderSize) {
                if (auto wh = parseWalHeader(wb); wh) {
                    walHeader = *wh;
                }
            }
        }
    }

    // ---- 헤더가 손상: WAL 의 헤더 이미지로만 복구할 수 있다 ----
    if (!header) {
        const auto code = header.error().code;
        if ((code != ErrorCode::Corrupted && code != ErrorCode::ChecksumMismatch) || !walHeader) {
            return std::unexpected(header.error());
        }
        auto scan = scanWal(*walFile_, *walHeader, options_.limits.maxWalSize);
        if (!scan) {
            return std::unexpected(scan.error());
        }
        if (!scan->pages.contains(kHeaderPageId)) {
            return std::unexpected(header.error());
        }
        return replay(*scan, nullptr);
    }

    const FileHeader h = *header;
    if (!options_.readOnly && (h.formatVersion > kFormatVersion ||
                               (h.readOnlyCompatFeatures & ~kKnownReadOnlyCompatFeatures) != 0)) {
        return makeError(ErrorCode::UnsupportedFormat,
                         "database was written by a newer Datoryta format; open it read-only");
    }
    if (!useWal) {
        committed_ = h;
        pool_ = std::make_unique<BufferPool>(dataFile_.get(), h.pageSize, options_.cacheSize / h.pageSize,
                                             !options_.readOnly, nullptr);
        return {};
    }
    auto makeWal = [&](u64 generation, u64 startLsn) -> Status {
        if (!walFile_) {
            auto wf = backend_->openFile(walPath_, FileOpenOptions{FileOpenMode::OpenOrCreate, true});
            if (!wf) {
                return std::unexpected(wf.error());
            }
            walFile_ = std::move(*wf);
        }
        wal_ = std::make_unique<Wal>(walFile_.get(), h.pageSize, h.databaseId);
        if (auto s = wal_->reset(generation, startLsn); !s) {
            return s;
        }
        return backend_->syncDirectory(path_.parent_path());
    };
    auto finishPlain = [&]() -> Status {
        committed_ = h;
        pool_ = std::make_unique<BufferPool>(dataFile_.get(), h.pageSize, options_.cacheSize / h.pageSize,
                                             !options_.readOnly, [this](u64 lsn) -> Status {
                                                 std::lock_guard wl(walMutex_);
                                                 return wal_ ? wal_->syncTo(lsn) : Status{};
                                             });
        return {};
    };

    if (!walExists) {
        if (!options_.readOnly) {
            if (auto s = makeWal(h.walGeneration, h.checkpointLsn + 1); !s) {
                return s;
            }
        }
        return finishPlain();
    }
    if (walHeader) {
        if (walHeader->databaseId != h.databaseId || walHeader->pageSize != h.pageSize) {
            return makeError(ErrorCode::Corrupted, "WAL file belongs to a different database",
                             os::displayPath(walPath_));
        }
        if (walHeader->generation == h.walGeneration) {
            auto scan = scanWal(*walFile_, *walHeader, options_.limits.maxWalSize);
            if (!scan) {
                return std::unexpected(scan.error());
            }
            if (scan->transactions > 0 || scan->discardedBytes > 0) {
                return replay(*scan, &h);
            }
            if (!options_.readOnly) {
                wal_ = std::make_unique<Wal>(walFile_.get(), h.pageSize, h.databaseId);
                // 기록 없음 — 같은 세대로 이어 쓴다 (헤더를 다시 쓰고 자른다)
                if (auto s = wal_->reset(h.walGeneration, scan->nextLsn); !s) {
                    return s;
                }
            }
            return finishPlain();
        }
        if (walHeader->generation + 1 == h.walGeneration) {
            // 체크포인트가 데이터 파일 동기화 뒤 WAL 을 비우기 전에 끊겼다 — WAL 은 이미 반영됐다
            if (!options_.readOnly) {
                if (auto s = makeWal(h.walGeneration, h.checkpointLsn + 1); !s) {
                    return s;
                }
            }
            return finishPlain();
        }
        return makeError(ErrorCode::Corrupted,
                         "WAL generation " + std::to_string(walHeader->generation) +
                             " does not match the database (" + std::to_string(h.walGeneration) + ")",
                         os::displayPath(walPath_));
    }
    // WAL 헤더가 무효: 만들기 · 비우기 도중에 끊긴 것이면 커밋된 기록이 없다
    if (walSize > kWalHeaderSize) {
        WalHeaderInfo assumed;
        assumed.pageSize = h.pageSize;
        assumed.databaseId = h.databaseId;
        assumed.generation = h.walGeneration;
        assumed.startLsn = h.checkpointLsn + 1;
        auto scan = scanWal(*walFile_, assumed, options_.limits.maxWalSize);
        if (!scan) {
            return std::unexpected(scan.error());
        }
        if (scan->transactions > 0) {
            return makeError(ErrorCode::Corrupted,
                             "WAL header is damaged but the log holds committed transactions — refusing to discard "
                             "them",
                             os::displayPath(walPath_));
        }
    }
    if (!options_.readOnly) {
        if (walSize > 0 && options_.preserveDiscardedWal) {
            // 무효 헤더의 WAL 을 버리기 전에 남겨 둔다
            const auto keep = withSuffix(walPath_, ".discarded-" + randomHex());
            walFile_.reset();
            if (auto s = backend_->renameNoReplace(walPath_, keep); !s) {
                return s;
            }
            recovery_.preservedWalPath = os::displayPath(keep);
        }
        if (auto s = makeWal(h.walGeneration, h.checkpointLsn + 1); !s) {
            return s;
        }
    }
    return finishPlain();
}

Status Engine::replay(WalScanResult& scan, const FileHeader* fileHeader) {
    recovery_.performed = scan.transactions > 0;
    recovery_.transactionsApplied = scan.transactions;
    recovery_.pagesApplied = scan.pages.size();
    recovery_.discardedBytes = scan.discardedBytes;

    FileHeader h;
    if (auto it = scan.pages.find(kHeaderPageId); it != scan.pages.end()) {
        auto parsed = parseFileHeader(it->second);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        h = *parsed;
        if (h.databaseId != scan.header.databaseId || h.pageSize != scan.header.pageSize) {
            return makeError(ErrorCode::Corrupted, "WAL header image belongs to a different database");
        }
    } else if (fileHeader) {
        h = *fileHeader;
    } else {
        return corrupted("no valid database header to recover from");
    }
    if (h.pageCount > options_.limits.maxDatabaseSize / h.pageSize) {
        return makeError(ErrorCode::LimitExceeded, "database is larger than limits.maxDatabaseSize");
    }
    const u32 ps = h.pageSize;
    for (const auto& [id, page] : scan.pages) {
        if (id >= h.pageCount) {
            return corrupted("WAL page image beyond the recovered page count", pageContext(id));
        }
    }

    if (options_.readOnly) {
        // 파일은 건드리지 않는다 — 메모리 오버레이
        committed_ = h;
        pool_ = std::make_unique<BufferPool>(dataFile_.get(), ps, options_.cacheSize / ps, false, nullptr);
        for (auto& [id, page] : scan.pages) {
            pool_->installOverlay(id, std::make_shared<const PageBuf>(std::move(page)));
        }
        recovery_.appliedInMemoryOnly = true;
        return {};
    }

    if (scan.discardedBytes > 0 && options_.preserveDiscardedWal) {
        // 버리는 끝부분 (커밋되지 않은 · 손상된 기록) 을 포함한 원본 WAL 을 복사해 둔다
        const auto keep = withSuffix(walPath_, ".discarded-" + randomHex());
        auto out = backend_->openFile(keep, FileOpenOptions{FileOpenMode::CreateNew, true});
        if (!out) {
            return std::unexpected(out.error());
        }
        PageBuf chunk(1 << 20);
        for (u64 at = 0; at < scan.fileSize;) {
            auto r = walFile_->readAt(at, chunk);
            if (!r) {
                return std::unexpected(r.error());
            }
            if (*r == 0) {
                break;
            }
            if (auto s = (*out)->writeAt(at, ConstByteSpan(chunk.data(), *r)); !s) {
                return s;
            }
            at += *r;
        }
        if (auto s = (*out)->sync(); !s) {
            return s;
        }
        recovery_.preservedWalPath = os::displayPath(keep);
    }

    // 1 · 2. 이미지 적용 + 동기화
    for (const auto& [id, page] : scan.pages) {
        if (auto s = dataFile_->writeAt(id * ps, page); !s) {
            return s;
        }
    }
    testing::crashPoint("recovery.after_apply");
    if (auto s = dataFile_->sync(); !s) {
        return s;
    }
    // 3. 새 세대 헤더
    FileHeader next = h;
    next.walGeneration = scan.header.generation + 1;
    next.checkpointLsn = scan.nextLsn - 1;
    {
        PageBuf page0(ps);
        writeFileHeader(next, page0);
        if (auto s = dataFile_->writeAt(0, page0); !s) {
            return s;
        }
        if (auto s = dataFile_->sync(); !s) {
            return s;
        }
    }
    testing::crashPoint("recovery.after_header_sync");
    // 4. WAL 비우기
    wal_ = std::make_unique<Wal>(walFile_.get(), ps, h.databaseId);
    if (auto s = wal_->reset(next.walGeneration, next.checkpointLsn + 1); !s) {
        return s;
    }
    committed_ = next;
    pool_ = std::make_unique<BufferPool>(dataFile_.get(), ps, options_.cacheSize / ps, true, [this](u64 lsn) -> Status {
        std::lock_guard wl(walMutex_);
        return wal_ ? wal_->syncTo(lsn) : Status{};
    });
    auto size = dataFile_->size();
    if (!size) {
        return std::unexpected(size.error());
    }
    if (*size < next.pageCount * ps) {
        return corrupted("database file is shorter than its page count after recovery");
    }
    return {};
}

Status Engine::loadCatalog() {
    // 카탈로그 트리를 직접 순회한다 (열기 도중 — 다른 스레드는 아직 이 엔진을 볼 수 없다)
    class OpenContext final : public PageContext {
    public:
        OpenContext(Engine& e) : e_(e) {}
        u32 pageSize() const noexcept override { return e_.pageSize(); }
        const DatabaseLimits& limits() const noexcept override { return e_.options().limits; }
        u64 pageCount() const noexcept override { return e_.committedHeader().pageCount; }
        Result<PageRef> read(PageId id) override {
            if (id == kNullPage || id >= pageCount()) {
                return corrupted("page id out of range", pageContext(id));
            }
            return e_.pool().get(id);
        }
        Result<PageBuf*> mutate(PageId) override { return makeError(ErrorCode::ReadOnly, "open"); }
        Result<PageId> allocate(PageType) override { return makeError(ErrorCode::ReadOnly, "open"); }
        Status release(PageId) override { return makeError(ErrorCode::ReadOnly, "open"); }

    private:
        Engine& e_;
    } ctx(*this);
    const TreeHandle catalog{committed_.catalogRoot, 0};
    auto pos = BTree::first(ctx, catalog);
    if (!pos) {
        return std::unexpected(pos.error());
    }
    collections_.clear();
    if (!*pos) {
        if (committed_.collectionCount != 0) {
            return corrupted("catalog is empty but the header counts collections");
        }
        return {};
    }
    LeafPosition p = std::move(**pos);
    for (;;) {
        auto v = BTree::view(p);
        if (!v) {
            return std::unexpected(v.error());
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
        if (auto s = BTree::readStored(ctx, fv, 0, value); !s) {
            return s;
        }
        auto d = decodeDescriptor(v->key(p.index), value);
        if (!d) {
            return std::unexpected(d.error());
        }
        if (d->root >= committed_.pageCount || d->id >= committed_.nextCollectionId || collections_.contains(d->id)) {
            return corrupted("catalog entry is inconsistent", d->name);
        }
        collections_.emplace(d->id, std::move(*d));
        if (collections_.size() > options_.limits.maxCollectionCount) {
            return makeError(ErrorCode::LimitExceeded, "database has more collections than limits.maxCollectionCount");
        }
        auto n = BTree::next(ctx, p, 0);
        if (!n) {
            return std::unexpected(n.error());
        }
        if (!*n) {
            break;
        }
    }
    if (collections_.size() != committed_.collectionCount) {
        return corrupted("header collection count does not match the catalog");
    }
    return {};
}

} // namespace datoryta::detail
