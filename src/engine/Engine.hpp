#pragma once
// Engine — Datoryta 저장 엔진 (Database 공개 객체 뒤의 공유 상태). docs/Architecture.md · docs/Transactions.md
//
// 동시성 (docs/Concurrency.md)
// - WriterSlot: 쓰기 트랜잭션 하나 (스레드에 묶이지 않는 잠금 — 다른 스레드에서 commit 해도 된다).
// - Gate: 읽기 트랜잭션 수 · 설치 (commit 의 공개 단계) 를 조정한다. 설치는 읽기가 0 일 때만, 설치를 기다리는 동안
//   새 읽기는 기다린다 (쓰기 우선). 모든 대기는 lockTimeout 까지 — 넘으면 Busy.
// - BufferPool · Wal · 카탈로그 캐시는 각자 뮤텍스 또는 위 잠금으로 보호된다.
// 수명: TxState 가 shared_ptr<Engine> 을 가진다. close() 뒤 남은 객체의 연산은 InvalidState.

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

#include <datoryta/database/Database.hpp>

#include "btree/BTree.hpp"
#include "buffer/BufferPool.hpp"
#include "page/PageFormat.hpp"
#include "wal/Wal.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

class Engine;

struct CollectionDescriptor {
    u64 id = 0;
    std::string name;
    PageId root = kNullPage;
    u64 count = 0;
    CollectionOptions options;
    u64 createdTx = 0;
};

[[nodiscard]] std::string encodeDescriptor(const CollectionDescriptor& d);
[[nodiscard]] Result<CollectionDescriptor> decodeDescriptor(std::string_view name, std::string_view bytes);
[[nodiscard]] Status validateCollectionName(std::string_view name);

// 읽기 트랜잭션 수 · 설치 조정 (스레드에 묶이지 않는다)
class Gate {
public:
    [[nodiscard]] Status enterRead(std::chrono::milliseconds timeout);
    void exitRead() noexcept;
    [[nodiscard]] Status beginInstall(std::chrono::milliseconds timeout);
    void endInstall() noexcept;
    [[nodiscard]] u64 readers() const;

private:
    mutable std::mutex m_;
    std::condition_variable cv_;
    u64 readers_ = 0;
    bool installing_ = false;
    u32 waitingInstallers_ = 0;
};

class WriterSlot {
public:
    [[nodiscard]] Status acquire(std::chrono::milliseconds timeout);
    void release() noexcept;

private:
    std::mutex m_;
    std::condition_variable cv_;
    bool held_ = false;
};

struct TxState {
    std::shared_ptr<Engine> engine;
    bool write = false;
    bool active = false;
    bool failed = false;
    u64 id = 0;           // 쓰기: 커밋 ID, 읽기: 본 마지막 커밋
    u64 modifications = 0; // 커서 무효화용 변경 카운터
    // ---- 쓰기 트랜잭션 ----
    FileHeader header;     // 트랜잭션 전용 헤더 사본 (페이지 할당 · 카탈로그 루트)
    std::unordered_map<PageId, std::shared_ptr<PageBuf>> dirty;
    u64 dirtyBytes = 0;
    std::map<u64, std::optional<CollectionDescriptor>> collections; // 바뀐 컬렉션 (nullopt = 삭제)
    bool usedCompression = false;

    ~TxState();
};

class Engine : public std::enable_shared_from_this<Engine> {
public:
    [[nodiscard]] static Result<std::shared_ptr<Engine>> open(const std::filesystem::path& path,
                                                              const DatabaseOptions& options, bool inMemory);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    [[nodiscard]] Status close();
    [[nodiscard]] bool isOpen() const noexcept { return !closed_.load(); }
    [[nodiscard]] bool readOnly() const noexcept { return options_.readOnly; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    [[nodiscard]] const DatabaseOptions& options() const noexcept { return options_; }
    [[nodiscard]] u32 pageSize() const noexcept { return committed_.pageSize; }
    [[nodiscard]] u32 effectiveMaxKeySize() const noexcept;

    // ---- 트랜잭션 ----
    [[nodiscard]] Result<std::shared_ptr<TxState>> beginRead(std::chrono::milliseconds timeout);
    [[nodiscard]] Result<std::shared_ptr<TxState>> beginWrite(std::chrono::milliseconds timeout);
    [[nodiscard]] Status commit(TxState& tx);
    void rollback(TxState& tx) noexcept;
    void endRead(TxState& tx) noexcept;
    [[nodiscard]] std::chrono::milliseconds timeoutOf(const TransactionOptions& o) const noexcept;
    // 트랜잭션이 이 엔진에서 쓸 수 있는 상태인가
    [[nodiscard]] Status checkTx(const TxState& tx, bool needWrite) const;

    // ---- 페이지 접근 ----
    [[nodiscard]] std::unique_ptr<PageContext> context(TxState& tx);

    // ---- 카탈로그 ----
    [[nodiscard]] Result<CollectionDescriptor> createCollection(TxState& tx, std::string_view name,
                                                                const CollectionOptions& options);
    [[nodiscard]] Result<std::optional<CollectionDescriptor>> findCollection(const TxState& tx, std::string_view name);
    [[nodiscard]] Result<CollectionDescriptor> collectionById(const TxState& tx, u64 id);
    [[nodiscard]] Status dropCollection(TxState& tx, std::string_view name);
    [[nodiscard]] Status renameCollection(TxState& tx, std::string_view from, std::string_view to);
    [[nodiscard]] Result<std::vector<CollectionDescriptor>> listCollections(const TxState& tx);
    void updateCollection(TxState& tx, const CollectionDescriptor& d);

    // ---- 유지보수 ----
    [[nodiscard]] Status checkpoint();
    [[nodiscard]] Status sync();
    [[nodiscard]] Result<DatabaseInfo> info();
    [[nodiscard]] Result<DatabaseStatistics> statistics(bool includeCollections);
    [[nodiscard]] Result<IntegrityReport> verify(const VerifyOptions& options);
    [[nodiscard]] RecoveryReport recoveryReport() const { return recovery_; }
    // 백업: 읽기 트랜잭션 안에서 커밋된 페이지 전체를 target 파일에 쓴다 (동기화까지)
    [[nodiscard]] Status writeSnapshot(TxState& readTx, StorageFile& target, u64& pagesOut, u64& lastTxOut);
    [[nodiscard]] const std::shared_ptr<StorageBackend>& backend() const noexcept { return backend_; }

    // ---- 내부 (WriteContext 등) ----
    [[nodiscard]] BufferPool& pool() noexcept { return *pool_; }
    [[nodiscard]] const FileHeader& committedHeader() const noexcept { return committed_; }

    explicit Engine(std::filesystem::path path, DatabaseOptions options);

private:
    [[nodiscard]] Status openFiles(bool inMemory);
    [[nodiscard]] Status recover();
    [[nodiscard]] Status replay(WalScanResult& scan, const FileHeader* fileHeader);
    [[nodiscard]] Status loadCatalog();
    [[nodiscard]] Status checkpointLocked();
    [[nodiscard]] Status applyCatalog(TxState& tx, PageContext& ctx);
    [[nodiscard]] Status writeHeaderPage(const FileHeader& h);
    void releaseFiles() noexcept;

    std::filesystem::path path_;
    std::filesystem::path walPath_;
    DatabaseOptions options_;
    std::shared_ptr<StorageBackend> backend_;
    std::unique_ptr<StorageLock> lock_;
    std::unique_ptr<StorageFile> dataFile_;
    std::unique_ptr<StorageFile> walFile_;
    std::unique_ptr<Wal> wal_;
    std::unique_ptr<BufferPool> pool_;
    bool inMemory_ = false;

    FileHeader committed_;          // 커밋된 헤더 (설치 중에만 바뀐다)
    mutable std::mutex catalogMutex_;
    std::map<u64, CollectionDescriptor> collections_; // 커밋된 카탈로그 캐시 (ID)

    Gate gate_;
    WriterSlot writer_;
    std::mutex walMutex_;           // WAL 동기화 (교체 시 · sync())
    std::atomic<bool> closed_{false};
    std::atomic<bool> failed_{false};
    mutable std::mutex failureMutex_;
    std::string failure_;
    RecoveryReport recovery_;

    void setFailed(std::string message) {
        {
            std::lock_guard l(failureMutex_);
            if (failure_.empty()) {
                failure_ = std::move(message);
            }
        }
        failed_.store(true);
    }
    [[nodiscard]] std::string failureMessage() const {
        std::lock_guard l(failureMutex_);
        return failure_;
    }

    std::atomic<u64> commits_{0}, rollbacks_{0}, checkpoints_{0};
};

} // namespace datoryta::detail
