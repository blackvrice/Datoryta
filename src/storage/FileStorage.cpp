// 운영체제 파일 백엔드 — 플랫폼 구현 (os::) 에 넘긴다.
#include "storage/OsFile.hpp"


namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

StorageFile::~StorageFile() = default;
StorageLock::~StorageLock() = default;
StorageBackend::~StorageBackend() = default;

namespace detail::os {
std::string displayPath(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
} // namespace detail::os

namespace {

class FileStorageBackend final : public StorageBackend {
public:
    std::string_view name() const noexcept override { return "file"; }
    bool persistent() const noexcept override { return true; }
    Result<std::unique_ptr<StorageFile>> openFile(const std::filesystem::path& path,
                                                  const FileOpenOptions& options) override {
        return detail::os::openFile(path, options);
    }
    Result<bool> exists(const std::filesystem::path& path) override { return detail::os::exists(path); }
    Status remove(const std::filesystem::path& path) override { return detail::os::remove(path); }
    Status renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to) override {
        return detail::os::renameNoReplace(from, to);
    }
    Status syncDirectory(const std::filesystem::path& directory) override {
        return detail::os::syncDirectory(directory);
    }
    Result<std::unique_ptr<StorageLock>> lock(const std::filesystem::path& path, LockMode mode,
                                              std::chrono::milliseconds timeout) override {
        return detail::os::lockFile(path, mode, timeout);
    }
};

} // namespace

std::shared_ptr<StorageBackend> fileStorage() {
    static const std::shared_ptr<StorageBackend> backend = std::make_shared<FileStorageBackend>();
    return backend;
}

} // namespace datoryta
