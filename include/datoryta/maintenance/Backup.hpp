#pragma once
// 백업 · 복원. docs/BackupRestore.md
//
//   DatabaseBackup::create(db, "backup.daty");                 // 일관된 전체 백업 (읽기 트랜잭션 스냅샷)
//   auto report = DatabaseBackup::verify("backup.daty");       // 열어서 무결성 검사
//   DatabaseBackup::restore("backup.daty", "game.daty", {});   // 대상이 있으면 AlreadyExists
//
// - 백업은 실행 중인 데이터베이스의 파일을 그대로 복사하지 않는다: 읽기 트랜잭션 하나 안에서 커밋된 페이지 (버퍼 풀의
//   체크포인트 전 페이지 포함) 를 읽어 새 데이터베이스 파일을 만든다. 결과는 WAL 이 필요 없는 완결된 .daty 파일이다.
// - 같은 폴더의 임시 파일 (<target>.daty-tmp-<n>) 에 쓰고 동기화한 뒤 이름을 바꾼다 (덮어쓰지 않는다). 실패하면 임시 파일을 지운다.
// - restore: 백업을 먼저 검증한다. 대상이 이미 있으면 overwrite 가 없을 때 AlreadyExists, 있으면 기존 파일 (와 WAL) 을
//   <target>.pre-restore-<n> 으로 옮겨 보존한 뒤 바꿔 넣는다 (기존 데이터를 지우지 않는다). 대상이 열려 있으면 Busy.
// - 백업 패키지 (DATORYTA_HAS_ARCHIVE): 스냅샷 + manifest.json 을 Archivoryta 로 .tar.zst 에 담는다.
// 스레드 안전: create 는 다른 스레드의 읽기 · 쓰기와 함께 진행된다 (그동안 커밋은 기다린다 — Transaction.hpp).

#include <filesystem>

#include <datoryta/database/Database.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

struct BackupOptions {
    bool overwrite = false;    // 대상이 있으면 바꾼다 (원래 파일은 지운다 — 백업 파일은 사용자 데이터가 아닌 것으로 본다)
    bool verify = true;        // 만든 뒤 다시 열어 무결성 검사
};

struct RestoreOptions {
    bool overwrite = false;    // 대상이 있으면 <target>.pre-restore-<n> 으로 옮기고 바꿔 넣는다
    bool verify = true;        // 백업을 먼저 검사 (실패하면 대상을 건드리지 않는다)
};

struct BackupResult {
    std::filesystem::path path;
    u64 pageCount = 0;
    u64 bytes = 0;
    u64 lastCommittedTransaction = 0;
    std::filesystem::path preservedPath; // restore: 옮겨 둔 기존 파일 (없으면 비어 있다)
};

class DATORYTA_API DatabaseBackup {
public:
    [[nodiscard]] static Result<BackupResult> create(Database& database, const std::filesystem::path& target,
                                                     const BackupOptions& options = {});
    [[nodiscard]] static Result<IntegrityReport> verify(const std::filesystem::path& backup);
    [[nodiscard]] static Result<BackupResult> restore(const std::filesystem::path& backup,
                                                      const std::filesystem::path& target,
                                                      const RestoreOptions& options = {});

    // 백업 패키지 (.tar.zst: database.daty + manifest.json). 이 빌드에 Archive 기능이 없으면 UnsupportedFeature
    [[nodiscard]] static Result<BackupResult> createPackage(Database& database, const std::filesystem::path& target,
                                                            const BackupOptions& options = {});
    // 패키지를 풀어 검증한 뒤 target 으로 복원
    [[nodiscard]] static Result<BackupResult> restorePackage(const std::filesystem::path& package,
                                                             const std::filesystem::path& target,
                                                             const RestoreOptions& options = {});
    [[nodiscard]] static bool packageSupported() noexcept;
};

} // namespace datoryta
