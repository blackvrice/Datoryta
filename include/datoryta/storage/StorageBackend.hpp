#pragma once
// Storage — 저장 백엔드 추상화. docs/StorageEngine.md
//
// Datoryta 엔진은 운영체제 파일을 직접 만지지 않고 StorageBackend / StorageFile 을 거친다.
//   fileStorage()          운영체제 파일 (Windows: ReadFile/WriteFile + FlushFileBuffers + LockFileEx,
//                          POSIX: pread/pwrite + fdatasync (macOS F_FULLFSYNC) + flock)
//   createMemoryStorage()  프로세스 메모리 안의 이름 있는 파일 (MemoryStorage — 시험 · 캐시 · 임시 데이터)
// 사용자 구현도 넣을 수 있다 (DatabaseOptions::backend) — 장애 주입 시험이 이 경로를 쓴다.
//
// 규약
// - readAt 은 끝 (EOF) 에서 짧게 읽을 수 있다 (읽은 바이트 수를 돌려준다). 그 밖의 짧은 읽기는 구현이 반복한다.
// - writeAt 은 전부 쓰거나 오류다 (부분 쓰기를 성공으로 돌려주지 않는다). 파일 끝을 넘는 쓰기는 파일을 늘린다.
// - sync 는 그 파일의 내용을 영속 저장 장치까지 내려보낸다. 실패하면 IoError — 엔진은 그 뒤 데이터베이스를 실패 상태로 둔다.
// - 오류 코드: 공간 부족 DiskFull, 접근 거부 PermissionDenied, 잠금 실패 Busy, 그 밖 IoError.
// 스레드 안전: StorageBackend 는 여러 스레드에서 불러도 된다. StorageFile 하나의 readAt/writeAt 은 서로 다른 스레드에서
// 동시에 불러도 된다 (위치 지정 IO). truncate · sync 는 엔진이 쓰기와 겹치지 않게 부른다.

#include <chrono>
#include <filesystem>
#include <memory>
#include <string_view>

#include <datoryta/core/Error.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

enum class FileOpenMode : u8 {
    OpenExisting = 0, // 없으면 NotFound
    CreateNew = 1,    // 있으면 AlreadyExists
    OpenOrCreate = 2,
};

struct FileOpenOptions {
    FileOpenMode mode = FileOpenMode::OpenExisting;
    bool write = false; // false: 읽기 전용 핸들
};

class DATORYTA_API StorageFile {
public:
    virtual ~StorageFile();
    // offset 에서 out.size() 바이트까지 읽는다. 끝에서 짧게 읽으면 실제 바이트 수 (0 = EOF)
    [[nodiscard]] virtual Result<usize> readAt(u64 offset, ByteSpan out) = 0;
    [[nodiscard]] virtual Status writeAt(u64 offset, ConstByteSpan data) = 0;
    [[nodiscard]] virtual Status sync() = 0;
    [[nodiscard]] virtual Result<u64> size() = 0;
    [[nodiscard]] virtual Status truncate(u64 size) = 0;
};

enum class LockMode : u8 {
    Shared = 0,    // 읽기 전용 열기 — 여러 프로세스가 함께 가질 수 있다
    Exclusive = 1, // 읽기 · 쓰기 열기 — 다른 어떤 잠금과도 함께 가질 수 없다
};

// 잠금 객체 — 소멸하면 풀린다
class DATORYTA_API StorageLock {
public:
    virtual ~StorageLock();
};

class DATORYTA_API StorageBackend {
public:
    virtual ~StorageBackend();
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    // 메모리 백엔드는 false — 프로세스가 끝나면 데이터가 사라진다
    [[nodiscard]] virtual bool persistent() const noexcept = 0;
    [[nodiscard]] virtual Result<std::unique_ptr<StorageFile>> openFile(const std::filesystem::path& path,
                                                                       const FileOpenOptions& options) = 0;
    [[nodiscard]] virtual Result<bool> exists(const std::filesystem::path& path) = 0;
    // 없으면 NotFound
    [[nodiscard]] virtual Status remove(const std::filesystem::path& path) = 0;
    // 대상이 이미 있으면 AlreadyExists (덮어쓰지 않는다)
    [[nodiscard]] virtual Status renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to) = 0;
    // 디렉터리 항목 (파일 생성 · 이름 바꾸기) 을 영속화한다. 지원하지 않는 플랫폼에서는 아무것도 하지 않고 성공
    [[nodiscard]] virtual Status syncDirectory(const std::filesystem::path& directory) = 0;
    // 파일 잠금 (다중 프로세스 접근 제어 — docs/Concurrency.md). timeout 동안 다시 시도하고 못 얻으면 Busy
    [[nodiscard]] virtual Result<std::unique_ptr<StorageLock>> lock(const std::filesystem::path& path, LockMode mode,
                                                                    std::chrono::milliseconds timeout) = 0;
};

// 운영체제 파일 백엔드 (프로세스 전체에서 하나)
[[nodiscard]] DATORYTA_API std::shared_ptr<StorageBackend> fileStorage();
// 새 메모리 백엔드 (독립된 이름 공간). 백엔드가 살아 있는 동안 파일이 남는다
[[nodiscard]] DATORYTA_API std::shared_ptr<StorageBackend> createMemoryStorage();

} // namespace datoryta
