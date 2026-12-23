#pragma once
// 백업 · 패키지 공용 내부

#include <datoryta/maintenance/Backup.hpp>
#include <datoryta/storage/StorageBackend.hpp>

#include <datoryta/core/Version.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

[[nodiscard]] std::filesystem::path suffixed(const std::filesystem::path& p, std::string_view suffix);
[[nodiscard]] std::string randomTag();
[[nodiscard]] bool samePath(const std::filesystem::path& a, const std::filesystem::path& b);
[[nodiscard]] Status copyFile(StorageBackend& backend, const std::filesystem::path& from,
                              const std::filesystem::path& to, u64& bytes);
[[nodiscard]] Result<BackupResult> snapshotTo(Database& database, const std::filesystem::path& target,
                                              const BackupOptions& options);
[[nodiscard]] Result<BackupResult> restoreFile(const std::filesystem::path& backup,
                                               const std::filesystem::path& target, const RestoreOptions& options);

} // namespace datoryta::detail
