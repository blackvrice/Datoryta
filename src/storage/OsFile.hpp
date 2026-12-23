#pragma once
// 운영체제 파일 IO (플랫폼별 구현: windows/OsFileWindows.cpp · posix/OsFilePosix.cpp). 내부 헤더.

#include <chrono>
#include <filesystem>
#include <memory>

#include <datoryta/storage/StorageBackend.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail::os {

[[nodiscard]] Result<std::unique_ptr<StorageFile>> openFile(const std::filesystem::path& path,
                                                            const FileOpenOptions& options);
[[nodiscard]] Result<bool> exists(const std::filesystem::path& path);
[[nodiscard]] Status remove(const std::filesystem::path& path);
[[nodiscard]] Status renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to);
[[nodiscard]] Status syncDirectory(const std::filesystem::path& directory);
[[nodiscard]] Result<std::unique_ptr<StorageLock>> lockFile(const std::filesystem::path& path, LockMode mode,
                                                            std::chrono::milliseconds timeout);

// 경로를 UTF-8 문자열로 (오류 메시지용)
[[nodiscard]] std::string displayPath(const std::filesystem::path& path);

} // namespace datoryta::detail::os
