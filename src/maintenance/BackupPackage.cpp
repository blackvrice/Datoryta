// 백업 패키지 (DATORYTA_ENABLE_ARCHIVE): Archivoryta .tar.zst 안에 database.daty + manifest.json. docs/BackupRestore.md
//
// manifest.json (한 줄 JSON — 사람이 읽고 도구가 확인한다):
//   {"format":"datoryta-backup","formatVersion":1,"datoryta":"0.1.0","fileFormatVersion":1,"pageSize":4096,
//    "pageCount":N,"lastCommittedTransaction":T,"databaseId":"uuid","bytes":B,"sha256":"..."}
// SHA-256 은 우발적 손상 감지용이다 — 패키지를 만든 사람을 인증하지 않는다 (docs/Security.md).

#include <datoryta/maintenance/Backup.hpp>

#include <format>

#include <archivoryta/archive/ArchiveReader.hpp>
#include <archivoryta/archive/ArchiveWriter.hpp>
#include <axiontela/utility/Sha256.hpp>

#include "core/Internal.hpp"
#include "maintenance/BackupInternal.hpp"
#include "storage/OsFile.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace {

constexpr std::string_view kDatabaseEntry = "database.daty";
constexpr std::string_view kManifestEntry = "manifest.json";
constexpr u64 kMaxManifestSize = 64 * kKiB;

Error fromArchive(const archivoryta::Error& e) {
    ErrorCode code = ErrorCode::IoError;
    switch (e.code) {
    case archivoryta::ErrorCode::NotFound:
        code = ErrorCode::NotFound;
        break;
    case archivoryta::ErrorCode::AlreadyExists:
        code = ErrorCode::AlreadyExists;
        break;
    default:
        break;
    }
    Error out;
    out.code = code;
    out.message = "backup package: " + e.describe();
    out.context = e.context;
    out.systemCode = e.systemCode;
    return out;
}

Result<std::string> sha256File(const std::filesystem::path& path, u64& bytes) {
    auto file = fileStorage()->openFile(path, FileOpenOptions{FileOpenMode::OpenExisting, false});
    if (!file) {
        return std::unexpected(file.error());
    }
    axiontela::Sha256 h;
    std::vector<std::byte> chunk(1 << 20);
    u64 at = 0;
    for (;;) {
        auto r = (*file)->readAt(at, chunk);
        if (!r) {
            return std::unexpected(r.error());
        }
        if (*r == 0) {
            break;
        }
        h.update(std::span<const u8>(reinterpret_cast<const u8*>(chunk.data()), *r));
        at += *r;
    }
    bytes = at;
    return axiontela::toHex(h.finish());
}

// "key":"value" 또는 "key":number 를 찾는다 (이 모듈이 쓴 manifest 만 읽는다 — 일반 JSON 파서가 아니다)
std::optional<std::string> manifestField(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\":";
    const auto p = json.find(needle);
    if (p == std::string_view::npos) {
        return std::nullopt;
    }
    auto rest = json.substr(p + needle.size());
    if (!rest.empty() && rest.front() == '"') {
        const auto end = rest.find('"', 1);
        if (end == std::string_view::npos) {
            return std::nullopt;
        }
        return std::string(rest.substr(1, end - 1));
    }
    usize n = 0;
    while (n < rest.size() && rest[n] >= '0' && rest[n] <= '9') {
        ++n;
    }
    if (n == 0) {
        return std::nullopt;
    }
    return std::string(rest.substr(0, n));
}

struct TempDir {
    std::filesystem::path path;
    ~TempDir() {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }
};

} // namespace

bool DatabaseBackup::packageSupported() noexcept { return true; }

Result<BackupResult> DatabaseBackup::createPackage(Database& database, const std::filesystem::path& target,
                                                   const BackupOptions& options) {
    return detail::guarded([&]() -> Result<BackupResult> {
        if (target.empty()) {
            return makeError(ErrorCode::InvalidArgument, "package target path is empty");
        }
        auto& backend = *fileStorage();
        auto exists = backend.exists(target);
        if (!exists) {
            return std::unexpected(exists.error());
        }
        if (*exists && !options.overwrite) {
            return makeError(ErrorCode::AlreadyExists, "package target already exists (set overwrite to replace it)",
                             detail::os::displayPath(target));
        }
        // 1. 스냅샷 (검증 포함)
        const auto snapshot = detail::suffixed(target, ".snapshot-" + detail::randomTag());
        BackupOptions so;
        so.verify = true;
        auto snap = detail::snapshotTo(database, snapshot, so);
        struct Cleanup {
            const std::filesystem::path& p;
            ~Cleanup() { (void)fileStorage()->remove(p); }
        } cleanup{snapshot};
        if (!snap) {
            return std::unexpected(snap.error());
        }
        u64 bytes = 0;
        auto digest = sha256File(snapshot, bytes);
        if (!digest) {
            return std::unexpected(digest.error());
        }
        auto info = database.info();
        if (!info) {
            return std::unexpected(info.error());
        }
        const std::string manifest = std::format(
            "{{\"format\":\"datoryta-backup\",\"formatVersion\":1,\"datoryta\":\"{}\",\"fileFormatVersion\":{},"
            "\"pageSize\":{},\"pageCount\":{},\"lastCommittedTransaction\":{},\"databaseId\":\"{}\",\"bytes\":{},"
            "\"sha256\":\"{}\"}}\n",
            DATORYTA_VERSION_STRING, DATORYTA_FILE_FORMAT_VERSION, info->pageSize, snap->pageCount,
            snap->lastCommittedTransaction, info->databaseId, bytes, *digest);
        // 2. 패키지 (임시 이름 → 이름 바꾸기)
        const auto tmp = detail::suffixed(target, ".tmp-" + detail::randomTag());
        {
            auto writer = archivoryta::ArchiveWriter::create(tmp, archivoryta::ArchiveFormat::TarZstd);
            if (!writer) {
                return std::unexpected(fromArchive(writer.error()));
            }
            archivoryta::Status s = writer->addBuffer(kManifestEntry, detail::asBytes(manifest));
            if (s) {
                s = writer->addFile(snapshot, kDatabaseEntry);
            }
            if (s) {
                auto fin = writer->finish();
                if (!fin) {
                    s = std::unexpected(fin.error());
                }
            }
            if (!s) {
                (void)backend.remove(tmp);
                return std::unexpected(fromArchive(s.error()));
            }
        }
        if (auto f = backend.openFile(tmp, FileOpenOptions{FileOpenMode::OpenExisting, true}); f) {
            if (auto s = (*f)->sync(); !s) {
                f->reset();
                (void)backend.remove(tmp);
                return std::unexpected(s.error());
            }
        }
        std::filesystem::path old;
        if (*exists) {
            old = detail::suffixed(target, ".replaced-" + detail::randomTag());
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
        (void)backend.syncDirectory(target.parent_path());
        if (!old.empty()) {
            (void)backend.remove(old);
        }
        BackupResult r = *snap;
        r.path = target;
        auto size = std::filesystem::file_size(target);
        r.bytes = size;
        return r;
    });
}

Result<BackupResult> DatabaseBackup::restorePackage(const std::filesystem::path& package,
                                                    const std::filesystem::path& target,
                                                    const RestoreOptions& options) {
    return detail::guarded([&]() -> Result<BackupResult> {
        auto reader = archivoryta::ArchiveReader::open(package);
        if (!reader) {
            return std::unexpected(fromArchive(reader.error()));
        }
        auto manifestBytes = reader->readEntry(kManifestEntry);
        if (!manifestBytes) {
            return std::unexpected(fromArchive(manifestBytes.error()));
        }
        if (manifestBytes->size() > kMaxManifestSize) {
            return makeError(ErrorCode::LimitExceeded, "package manifest is too large");
        }
        const std::string manifest(reinterpret_cast<const char*>(manifestBytes->data()), manifestBytes->size());
        if (manifestField(manifest, "format") != std::optional<std::string>("datoryta-backup")) {
            return makeError(ErrorCode::UnsupportedFormat, "not a Datoryta backup package", detail::os::displayPath(package));
        }
        if (manifestField(manifest, "formatVersion") != std::optional<std::string>("1")) {
            return makeError(ErrorCode::UnsupportedFormat, "unsupported backup package version");
        }
        const auto expectedSha = manifestField(manifest, "sha256");
        if (!expectedSha || expectedSha->size() != 64) {
            return makeError(ErrorCode::Corrupted, "package manifest has no valid sha256");
        }
        // 대상 옆 임시 폴더에 풀고 확인한 뒤 일반 복원 경로로 넘긴다
        TempDir dir{detail::suffixed(target, ".unpack-" + detail::randomTag())};
        std::error_code ec;
        std::filesystem::create_directory(dir.path, ec);
        if (ec) {
            return makeError(ErrorCode::IoError, "cannot create a temporary directory: " + ec.message(),
                             detail::os::displayPath(dir.path));
        }
        archivoryta::ExtractOptions eo;
        auto ex = reader->extractEntry(kDatabaseEntry, dir.path, eo);
        if (!ex) {
            return std::unexpected(fromArchive(ex.error()));
        }
        const auto extracted = dir.path / std::filesystem::path(std::string(kDatabaseEntry));
        u64 bytes = 0;
        auto digest = sha256File(extracted, bytes);
        if (!digest) {
            return std::unexpected(digest.error());
        }
        if (*digest != *expectedSha) {
            return makeError(ErrorCode::ChecksumMismatch, "database file in the package does not match its manifest sha256");
        }
        return detail::restoreFile(extracted, target, options);
    });
}

} // namespace datoryta
