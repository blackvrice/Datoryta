// 백업 · 복원. docs/BackupRestore.md

#include <datoryta/maintenance/Backup.hpp>

#include <chrono>
#include <random>

#include "core/Internal.hpp"
#include "engine/Engine.hpp"
#include "maintenance/BackupInternal.hpp"
#include "storage/OsFile.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace detail {

std::filesystem::path suffixed(const std::filesystem::path& p, std::string_view suffix) {
    auto s = p.native();
    s += std::filesystem::path(suffix).native();
    return std::filesystem::path(std::move(s));
}

std::string randomTag() {
    std::random_device rd;
    std::mt19937_64 g((static_cast<u64>(rd()) << 32) ^ rd() ^
                      static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count()));
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s(10, '0');
    u64 v = g();
    for (auto& c : s) {
        c = kHex[v & 15];
        v >>= 4;
    }
    return s;
}

bool samePath(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec1, ec2;
    const auto ca = std::filesystem::weakly_canonical(a, ec1);
    const auto cb = std::filesystem::weakly_canonical(b, ec2);
    if (ec1 || ec2) {
        return a == b;
    }
    return ca == cb;
}

// 바이트 복사 (동기화까지). target 은 새 파일이어야 한다
Status copyFile(StorageBackend& backend, const std::filesystem::path& from, const std::filesystem::path& to, u64& bytes) {
    auto in = backend.openFile(from, FileOpenOptions{FileOpenMode::OpenExisting, false});
    if (!in) {
        return std::unexpected(in.error());
    }
    auto out = backend.openFile(to, FileOpenOptions{FileOpenMode::CreateNew, true});
    if (!out) {
        return std::unexpected(out.error());
    }
    PageBuf chunk(1 << 20);
    u64 at = 0;
    for (;;) {
        auto r = (*in)->readAt(at, chunk);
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
    bytes = at;
    return (*out)->sync();
}

Result<BackupResult> snapshotTo(Database& database, const std::filesystem::path& target, const BackupOptions& options) {
    const auto& engine = database.engine();
    if (!engine || !engine->isOpen()) {
        return makeError(ErrorCode::InvalidState, "database is not open");
    }
    if (target.empty()) {
        return makeError(ErrorCode::InvalidArgument, "backup target path is empty");
    }
    if (samePath(target, engine->path())) {
        return makeError(ErrorCode::InvalidArgument, "backup target is the database itself", os::displayPath(target));
    }
    auto& backend = *fileStorage();
    auto exists = backend.exists(target);
    if (!exists) {
        return std::unexpected(exists.error());
    }
    if (*exists && !options.overwrite) {
        return makeError(ErrorCode::AlreadyExists, "backup target already exists (set overwrite to replace it)",
                         os::displayPath(target));
    }
    if (auto walExists = backend.exists(suffixed(target, "-wal")); walExists && *walExists) {
        return makeError(ErrorCode::AlreadyExists,
                         "a WAL file exists next to the backup target — it would be paired with the backup",
                         os::displayPath(suffixed(target, "-wal")));
    }
    const auto tmp = suffixed(target, ".daty-tmp-" + randomTag());
    BackupResult result;
    result.path = target;
    {
        auto file = backend.openFile(tmp, FileOpenOptions{FileOpenMode::CreateNew, true});
        if (!file) {
            return std::unexpected(file.error());
        }
        auto tx = engine->beginRead(engine->options().lockTimeout);
        if (!tx) {
            file->reset();
            (void)backend.remove(tmp);
            return std::unexpected(tx.error());
        }
        auto s = engine->writeSnapshot(**tx, **file, result.pageCount, result.lastCommittedTransaction);
        engine->endRead(**tx);
        if (s) {
            auto size = (*file)->size();
            if (size) {
                result.bytes = *size;
            } else {
                s = std::unexpected(size.error());
            }
        }
        file->reset();
        if (!s) {
            (void)backend.remove(tmp);
            return std::unexpected(s.error());
        }
    }
    // 임시 파일을 먼저 검증한다 — 검증에 실패한 백업이 이전의 멀쩡한 백업을 대신하지 않는다
    if (options.verify) {
        auto report = DatabaseBackup::verify(tmp);
        if (!report || !report->ok) {
            (void)backend.remove(tmp);
            if (!report) {
                return std::unexpected(report.error());
            }
            return makeError(ErrorCode::Corrupted, "backup failed verification — nothing was replaced",
                             os::displayPath(target));
        }
    }
    std::filesystem::path old;
    if (*exists) {
        // 다른 곳에서 열려 있는 데이터베이스는 바꾸지 않는다
        if (auto l = backend.lock(target, LockMode::Exclusive, std::chrono::milliseconds(0)); !l) {
            (void)backend.remove(tmp);
            return std::unexpected(l.error());
        }
        old = suffixed(target, ".replaced-" + randomTag());
        if (auto s = backend.renameNoReplace(target, old); !s) {
            (void)backend.remove(tmp);
            return std::unexpected(s.error());
        }
    }
    if (auto s = backend.renameNoReplace(tmp, target); !s) {
        if (!old.empty()) {
            (void)backend.renameNoReplace(old, target);
        }
        (void)backend.remove(tmp);
        return std::unexpected(s.error());
    }
    if (auto s = backend.syncDirectory(target.parent_path()); !s) {
        return std::unexpected(s.error());
    }
    if (!old.empty()) {
        (void)backend.remove(old);
    }
    return result;
}

Result<BackupResult> restoreFile(const std::filesystem::path& backup, const std::filesystem::path& target,
                                 const RestoreOptions& options) {
    if (backup.empty() || target.empty()) {
        return makeError(ErrorCode::InvalidArgument, "backup and target paths must not be empty");
    }
    if (samePath(backup, target)) {
        return makeError(ErrorCode::InvalidArgument, "backup and target are the same file");
    }
    auto& backend = *fileStorage();
    if (auto e = backend.exists(backup); !e) {
        return std::unexpected(e.error());
    } else if (!*e) {
        return makeError(ErrorCode::NotFound, "backup does not exist", os::displayPath(backup));
    }
    if (auto w = backend.exists(suffixed(backup, "-wal")); w && *w) {
        return makeError(ErrorCode::InvalidArgument,
                         "the backup has a WAL file next to it; open it read-write once (checkpoint) before restoring",
                         os::displayPath(backup));
    }
    // 백업을 먼저 검사한다 (실패하면 대상을 건드리지 않는다)
    BackupResult result;
    {
        DatabaseOptions o;
        o.mode = OpenMode::OpenExisting;
        o.readOnly = true;
        auto db = Database::open(backup, o);
        if (!db) {
            return std::unexpected(db.error());
        }
        auto info = db->info();
        if (!info) {
            return std::unexpected(info.error());
        }
        result.pageCount = info->pageCount;
        result.lastCommittedTransaction = info->lastCommittedTransaction;
        if (options.verify) {
            auto report = db->verify();
            if (!report) {
                return std::unexpected(report.error());
            }
            if (!report->ok) {
                return makeError(ErrorCode::Corrupted, "backup failed verification — target left untouched",
                                 os::displayPath(backup));
            }
        }
    }
    const auto targetWal = suffixed(target, "-wal");
    auto targetExists = backend.exists(target);
    if (!targetExists) {
        return std::unexpected(targetExists.error());
    }
    auto walExists = backend.exists(targetWal);
    if (!walExists) {
        return std::unexpected(walExists.error());
    }
    if ((*targetExists || *walExists) && !options.overwrite) {
        return makeError(ErrorCode::AlreadyExists, "restore target already exists (set overwrite to replace it)",
                         os::displayPath(target));
    }
    // 새 내용을 대상 옆 임시 파일에 먼저 만든다
    const auto tmp = suffixed(target, ".daty-tmp-" + randomTag());
    if (auto s = copyFile(backend, backup, tmp, result.bytes); !s) {
        (void)backend.remove(tmp);
        return std::unexpected(s.error());
    }
    std::unique_ptr<StorageLock> lock;
    if (*targetExists) {
        // 열려 있는 데이터베이스는 바꾸지 않는다
        auto l = backend.lock(target, LockMode::Exclusive, std::chrono::milliseconds(0));
        if (!l) {
            (void)backend.remove(tmp);
            return std::unexpected(l.error());
        }
        lock = std::move(*l);
    }
    if (*targetExists || *walExists) {
        // 기존 데이터를 지우지 않고 옮겨 둔다
        result.preservedPath = suffixed(target, ".pre-restore-" + randomTag());
        if (*targetExists) {
            if (auto s = backend.renameNoReplace(target, result.preservedPath); !s) {
                (void)backend.remove(tmp);
                return std::unexpected(s.error());
            }
        }
        if (*walExists) {
            if (auto s = backend.renameNoReplace(targetWal, suffixed(result.preservedPath, "-wal")); !s) {
                if (*targetExists) {
                    (void)backend.renameNoReplace(result.preservedPath, target);
                }
                (void)backend.remove(tmp);
                return std::unexpected(s.error());
            }
        }
    }
    lock.reset();
    if (auto s = backend.renameNoReplace(tmp, target); !s) {
        // 기존 파일을 원래 이름으로 되돌린다 (되돌리지 못하면 preservedPath 에 그대로 남아 있다)
        if (*targetExists) {
            (void)backend.renameNoReplace(result.preservedPath, target);
        }
        if (*walExists) {
            (void)backend.renameNoReplace(suffixed(result.preservedPath, "-wal"), targetWal);
        }
        (void)backend.remove(tmp);
        return std::unexpected(s.error());
    }
    if (auto s = backend.syncDirectory(target.parent_path()); !s) {
        return std::unexpected(s.error());
    }
    result.path = target;
    return result;
}

} // namespace detail

Result<BackupResult> DatabaseBackup::create(Database& database, const std::filesystem::path& target,
                                            const BackupOptions& options) {
    return detail::guarded([&]() { return detail::snapshotTo(database, target, options); });
}

Result<IntegrityReport> DatabaseBackup::verify(const std::filesystem::path& backup) {
    return detail::guarded([&]() -> Result<IntegrityReport> {
        DatabaseOptions o;
        o.mode = OpenMode::OpenExisting;
        o.readOnly = true;
        auto db = Database::open(backup, o);
        if (!db) {
            return std::unexpected(db.error());
        }
        return db->verify();
    });
}

Result<BackupResult> DatabaseBackup::restore(const std::filesystem::path& backup, const std::filesystem::path& target,
                                             const RestoreOptions& options) {
    return detail::guarded([&]() { return detail::restoreFile(backup, target, options); });
}

#if !DATORYTA_HAS_ARCHIVE
Result<BackupResult> DatabaseBackup::createPackage(Database&, const std::filesystem::path&, const BackupOptions&) {
    return makeError(ErrorCode::UnsupportedFeature, "this build has no backup package support (DATORYTA_ENABLE_ARCHIVE)");
}
Result<BackupResult> DatabaseBackup::restorePackage(const std::filesystem::path&, const std::filesystem::path&,
                                                    const RestoreOptions&) {
    return makeError(ErrorCode::UnsupportedFeature, "this build has no backup package support (DATORYTA_ENABLE_ARCHIVE)");
}
bool DatabaseBackup::packageSupported() noexcept { return false; }
#endif

} // namespace datoryta
