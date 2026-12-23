#pragma once
// Database — 임베디드 Key-Value 데이터베이스. docs/StorageEngine.md · docs/GettingStarted.md
//
//   auto db = datoryta::Database::open("application.daty");
//   if (!db) return 1;
//   auto users = db->openOrCreateCollection("users");
//
// 파일: <path> (데이터베이스 파일, 페이지 단위) · <path>-wal (Write-Ahead Log). 둘은 한 쌍이다 — 따로 옮기거나 지우지 말 것.
// 다중 프로세스: 읽기 · 쓰기로 열면 배타 잠금, 읽기 전용으로 열면 공유 잠금 (docs/Concurrency.md). 같은 프로세스에서도
// 같은 파일을 두 번 읽기 · 쓰기로 열 수 없다 (Busy).
// 수명: Database 는 공유 핸들이다 (복사하지 않고 이동한다). close() 또는 소멸에서 체크포인트하고 닫는다.
// 아직 살아 있는 트랜잭션 · 커서 · 컬렉션 핸들은 close() 뒤 InvalidState 를 돌려준다.
// 스레드 안전: Database · Collection 핸들은 여러 스레드에서 함께 써도 된다.

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <datoryta/database/Collection.hpp>
#include <datoryta/database/Options.hpp>
#include <datoryta/database/Transaction.hpp>
#include <datoryta/maintenance/Integrity.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

struct DatabaseInfo {
    std::string path;              // 메모리 데이터베이스는 "<memory>"
    std::string databaseId;        // UUID 문자열
    u32 formatVersion = 0;
    u32 minReaderVersion = 0;
    u32 pageSize = 0;
    u64 pageCount = 0;
    u64 freePageCount = 0;
    u64 fileSize = 0;              // 데이터 파일 크기 (바이트)
    u64 walSize = 0;               // WAL 크기 (바이트)
    u64 lastCommittedTransaction = 0;
    u64 walGeneration = 0;
    u64 collectionCount = 0;
    u64 requiredFeatures = 0;
    u64 createdUnixMs = 0;
    bool readOnly = false;
    bool inMemory = false;
    bool failed = false;           // IO 오류로 쓰기를 거부하는 상태 (다시 열어야 한다)
    Durability durability = Durability::Full;
    JournalMode journal = JournalMode::Wal;
};

struct DatabaseStatistics {
    DatabaseInfo info;
    CacheStatistics cache;
    std::vector<CollectionStatistics> collections;
    u64 commits = 0;
    u64 rollbacks = 0;
    u64 checkpoints = 0;
    u64 walBytesWritten = 0;
    u64 pagesRead = 0;     // 데이터 파일에서 읽은 페이지
    u64 pagesWritten = 0;  // 데이터 파일에 쓴 페이지
    u64 recoveredTransactions = 0; // 이번 열기에서 WAL 로 복구한 트랜잭션
};

// 열 때의 복구 결과 (docs/Recovery.md)
struct RecoveryReport {
    bool performed = false;          // WAL 에 적용할 기록이 있었다
    u64 transactionsApplied = 0;
    u64 pagesApplied = 0;
    u64 discardedBytes = 0;          // WAL 끝의 불완전 · 무효 기록 (커밋되지 않은 트랜잭션)
    std::string preservedWalPath;    // preserveDiscardedWal 로 남긴 원본 WAL (없으면 빈 문자열)
    bool appliedInMemoryOnly = false; // 읽기 전용 열기 — 파일은 그대로, 메모리에서만 적용
};

class DATORYTA_API Database {
public:
    [[nodiscard]] static Result<Database> open(const std::filesystem::path& path, const DatabaseOptions& options = {});
    // OpenMode::CreateNew 로 open
    [[nodiscard]] static Result<Database> create(const std::filesystem::path& path, DatabaseOptions options = {});
    // 새 메모리 데이터베이스 (MemoryStorage, journal 기본 None). 닫으면 사라진다
    [[nodiscard]] static Result<Database> openInMemory(DatabaseOptions options = {});

    Database() noexcept;
    Database(Database&&) noexcept;
    Database& operator=(Database&&) noexcept;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    ~Database(); // close() (오류는 무시 — 확인하려면 close() 를 직접 부른다)

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] bool isReadOnly() const noexcept;
    [[nodiscard]] const std::filesystem::path& path() const noexcept;
    // 체크포인트 (checkpointOnClose) 후 닫는다. 진행 중인 쓰기 트랜잭션이 있으면 Busy
    [[nodiscard]] Status close();

    // ---- 트랜잭션 ----
    [[nodiscard]] Result<WriteTransaction> beginWrite(const TransactionOptions& options = {});
    [[nodiscard]] Result<ReadTransaction> beginRead(const TransactionOptions& options = {});

    // ---- 컬렉션 (트랜잭션을 받지 않으면 그 호출만의 트랜잭션) ----
    [[nodiscard]] Result<Collection> createCollection(std::string_view name, const CollectionOptions& options = {});
    [[nodiscard]] Result<Collection> createCollection(WriteTransaction& tx, std::string_view name,
                                                      const CollectionOptions& options = {});
    [[nodiscard]] Result<Collection> openCollection(std::string_view name);
    [[nodiscard]] Result<Collection> openCollection(const Transaction& tx, std::string_view name);
    [[nodiscard]] Result<Collection> openOrCreateCollection(std::string_view name,
                                                            const CollectionOptions& options = {});
    [[nodiscard]] Result<Collection> openOrCreateCollection(WriteTransaction& tx, std::string_view name,
                                                            const CollectionOptions& options = {});
    [[nodiscard]] Status dropCollection(std::string_view name);
    [[nodiscard]] Status dropCollection(WriteTransaction& tx, std::string_view name);
    [[nodiscard]] Status renameCollection(std::string_view from, std::string_view to);
    [[nodiscard]] Status renameCollection(WriteTransaction& tx, std::string_view from, std::string_view to);
    [[nodiscard]] Result<std::vector<CollectionInfo>> listCollections();
    [[nodiscard]] Result<std::vector<CollectionInfo>> listCollections(const Transaction& tx);

    // ---- 유지보수 ----
    // 커밋된 페이지를 데이터 파일에 쓰고 동기화한 뒤 WAL 을 비운다 (쓰기 트랜잭션 잠금을 잡는다)
    [[nodiscard]] Status checkpoint();
    // 아직 동기화되지 않은 WAL 을 동기화한다 (Durability::NoSync 에서 지금까지의 커밋을 영속화)
    [[nodiscard]] Status sync();
    [[nodiscard]] Result<DatabaseInfo> info();
    // includeCollections: 컬렉션마다 트리를 순회해 페이지 · 바이트를 센다 (O(데이터 크기))
    [[nodiscard]] Result<DatabaseStatistics> statistics(bool includeCollections = true);
    [[nodiscard]] Result<IntegrityReport> verify(const VerifyOptions& options = {});
    // 이번 열기의 복구 결과
    [[nodiscard]] RecoveryReport recoveryReport() const;

    // 내부용
    [[nodiscard]] const std::shared_ptr<detail::Engine>& engine() const noexcept { return engine_; }
    explicit Database(std::shared_ptr<detail::Engine> engine) noexcept;

private:
    std::shared_ptr<detail::Engine> engine_;
};

} // namespace datoryta
