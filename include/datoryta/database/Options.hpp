#pragma once
// 데이터베이스 · 컬렉션 · 트랜잭션 옵션. docs/StorageEngine.md · docs/Durability.md

#include <chrono>
#include <memory>
#include <string>

#include <datoryta/core/Limits.hpp>
#include <datoryta/storage/StorageBackend.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

enum class OpenMode : u8 {
    OpenOrCreate = 0, // 없으면 만든다
    OpenExisting = 1, // 없으면 NotFound
    CreateNew = 2,    // 있으면 AlreadyExists (기존 파일을 절대 덮어쓰지 않는다)
};

// 커밋의 영속성 (docs/Durability.md)
enum class Durability : u8 {
    // commit() 이 돌아오기 전에 WAL 을 저장 장치까지 동기화한다 (FlushFileBuffers · fdatasync · F_FULLFSYNC).
    // 프로세스 비정상 종료 · 운영체제 장애 · 전원 차단 뒤에도 커밋된 트랜잭션이 남는다 (저장 장치가 동기화를 지킨다는 전제).
    Full = 0,
    // WAL 을 운영체제에 넘기기만 하고 동기화하지 않는다. 프로세스 비정상 종료에는 커밋이 남지만
    // 운영체제 장애 · 전원 차단 때는 마지막 커밋들을 잃을 수 있다 (손상은 없다 — 체크포인트 전에 WAL 을 동기화한다).
    NoSync = 1,
};

enum class JournalMode : u8 {
    Wal = 0,  // Write-Ahead Log (파일 백엔드 기본값, 유일하게 허용되는 값)
    None = 1, // WAL 없음 — 메모리 백엔드 전용 (원자성 · 격리는 유지, 장애 복구 없음). 영속 백엔드에서는 InvalidArgument
};

struct DatabaseOptions {
    OpenMode mode = OpenMode::OpenOrCreate;
    bool readOnly = false;              // true: 공유 잠금, 쓰기 거부 (ReadOnly). 복구가 필요한 WAL 은 메모리에서만 적용한다
    u32 pageSize = 4096;                // 만들 때만 쓴다 (4096 · 8192 · 16384 · 32768 · 65536). 열 때는 파일 값을 쓴다
    Durability durability = Durability::Full;
    JournalMode journal = JournalMode::Wal; // 메모리 데이터베이스 (openInMemory) 기본값은 None
    u64 cacheSize = 32 * kMiB;          // 버퍼 풀 크기 (바이트). 최소 16 페이지
    u64 walCheckpointSize = 16 * kMiB;  // 커밋 뒤 WAL 이 이 크기를 넘으면 자동 체크포인트. 0 = 자동 체크포인트 끔
    std::chrono::milliseconds lockTimeout{5000}; // 파일 잠금 · 쓰기 트랜잭션 · 커밋 대기 · 읽기 트랜잭션 대기 상한
    bool checkpointOnClose = true;      // close() 에서 체크포인트 (WAL 을 비운다)
    bool preserveDiscardedWal = true;   // 복구가 WAL 끝의 불완전한 기록을 버릴 때 원본 WAL 을 <db>-wal.discarded-<n> 으로 남긴다
    DatabaseLimits limits;
    std::shared_ptr<StorageBackend> backend; // 없으면 fileStorage()
};

enum class ValueCompression : u8 {
    None = 0,
    Lz4 = 1,  // Compressoryta LZ4 Frame
    Zstd = 2, // Compressoryta Zstandard
};

struct CollectionOptions {
    // 값 압축 (DATORYTA_ENABLE_COMPRESSION 빌드). 압축이 이득일 때만 압축한 형태로 저장한다 (docs/Compression.md)
    ValueCompression compression = ValueCompression::None;
    int compressionLevel = 0;       // 0 = codec 기본 수준
    u32 compressionMinSize = 64;    // 이보다 작은 값은 압축하지 않는다
};

struct TransactionOptions {
    // 0 이면 DatabaseOptions::lockTimeout
    std::chrono::milliseconds lockTimeout{0};
};

enum class PutMode : u8 {
    Upsert = 0,     // 있으면 바꾸고 없으면 넣는다
    InsertOnly = 1, // 이미 있으면 AlreadyExists
    UpdateOnly = 2, // 없으면 NotFound
};

[[nodiscard]] DATORYTA_API std::string_view durabilityName(Durability d) noexcept;
[[nodiscard]] DATORYTA_API std::string_view valueCompressionName(ValueCompression c) noexcept;
// 이 빌드가 그 압축 방식을 쓸 수 있는가 (None 은 항상 true)
[[nodiscard]] DATORYTA_API bool isCompressionSupported(ValueCompression c) noexcept;

} // namespace datoryta
