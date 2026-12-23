// 백업 · 복원 · 패키지

#include "support/TestSupport.hpp"

#include <atomic>
#include <thread>

#ifdef DATORYTA_TEST_ARCHIVE
#include <archivoryta/Archivoryta.hpp>
#endif

using namespace datoryta;
using namespace daty_test;

namespace {
void fill(Database& db, int n, std::string_view tag) {
    auto c = db.openOrCreateCollection("c");
    REQUIRE_OK(c);
    auto tx = db.beginWrite();
    REQUIRE_OK(tx);
    for (int i = 0; i < n; ++i) {
        REQUIRE_OK(c->put(*tx, keyFor(i), std::string(tag) + valueFor(i, i % 50 == 0 ? 9000 : 0)));
    }
    REQUIRE_OK(tx->commit());
}
} // namespace

TEST_CASE("backup is a consistent, self-contained database") {
    TempDir dir;
    const auto path = dir / "live.daty";
    const auto backup = dir / "backup.daty";
    auto db = Database::open(path);
    REQUIRE_OK(db);
    fill(*db, 2000, "v1-");
    // 체크포인트 전 (WAL 에만 있는) 커밋도 백업에 들어간다
    auto r = DatabaseBackup::create(*db, backup);
    REQUIRE_OK(r);
    CHECK(r->pageCount > 2);
    CHECK_FALSE(std::filesystem::exists(walOf(backup)));
    CHECK_ERR(DatabaseBackup::create(*db, backup), ErrorCode::AlreadyExists);
    CHECK_ERR(DatabaseBackup::create(*db, path), ErrorCode::InvalidArgument);
    fill(*db, 2000, "v2-"); // 백업 뒤 변경은 들어가지 않는다
    auto rep = DatabaseBackup::verify(backup);
    REQUIRE_OK(rep);
    CHECK(rep->ok);
    {
        auto b = Database::open(backup, DatabaseOptions{.mode = OpenMode::OpenExisting, .readOnly = true});
        REQUIRE_OK(b);
        auto c = b->openCollection("c");
        REQUIRE_OK(c);
        CHECK(*c->get(keyFor(100)) == "v1-" + valueFor(100, 9000));
        CHECK(*c->count() == 2000);
    }
    BackupOptions ow;
    ow.overwrite = true;
    REQUIRE_OK(DatabaseBackup::create(*db, backup, ow));
    auto b = Database::open(backup, DatabaseOptions{.mode = OpenMode::OpenExisting, .readOnly = true});
    REQUIRE_OK(b);
    CHECK(b->openCollection("c")->get(keyFor(1))->starts_with("v2-"));
}

TEST_CASE("restore preserves the existing database and refuses open targets") {
    TempDir dir;
    const auto path = dir / "live.daty";
    const auto backup = dir / "backup.daty";
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        fill(*db, 300, "old-");
        REQUIRE_OK(DatabaseBackup::create(*db, backup));
        fill(*db, 300, "new-");
        // 열려 있는 대상
        CHECK_ERR(DatabaseBackup::restore(backup, path, RestoreOptions{.overwrite = true}), ErrorCode::Busy);
    }
    CHECK_ERR(DatabaseBackup::restore(backup, path), ErrorCode::AlreadyExists);
    auto r = DatabaseBackup::restore(backup, path, RestoreOptions{.overwrite = true});
    REQUIRE_OK(r);
    REQUIRE_FALSE(r->preservedPath.empty());
    CHECK(std::filesystem::exists(r->preservedPath));
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        CHECK(db->openCollection("c")->get(keyFor(5))->starts_with("old-"));
    }
    {
        auto prev = Database::open(r->preservedPath, DatabaseOptions{.mode = OpenMode::OpenExisting});
        REQUIRE_OK(prev);
        CHECK(prev->openCollection("c")->get(keyFor(5))->starts_with("new-"));
    }
    // 새 위치로 복원
    auto r2 = DatabaseBackup::restore(backup, dir / "fresh.daty");
    REQUIRE_OK(r2);
    CHECK(r2->preservedPath.empty());
    // 손상된 백업은 대상을 건드리지 않는다
    const auto bad = dir / "bad.daty";
    std::filesystem::copy_file(backup, bad);
    flipByte(bad, 4096 + 100);
    const auto before = readAll(path);
    auto r3 = DatabaseBackup::restore(bad, path, RestoreOptions{.overwrite = true});
    CHECK_FALSE(r3);
    CHECK(readAll(path) == before);
    // 임시 파일이 남지 않았다
    for (auto& e : std::filesystem::directory_iterator(dir.path())) {
        CHECK(e.path().filename().string().find("tmp") == std::string::npos);
    }
}

TEST_CASE("backup packages") {
    TempDir dir;
    auto db = Database::open(dir / "live.daty");
    REQUIRE_OK(db);
    fill(*db, 500, "pkg-");
    const auto pkg = dir / "backup.tar.zst";
    if (!DatabaseBackup::packageSupported()) {
        CHECK_ERR(DatabaseBackup::createPackage(*db, pkg), ErrorCode::UnsupportedFeature);
        return;
    }
    auto r = DatabaseBackup::createPackage(*db, pkg);
    REQUIRE_OK(r);
    CHECK(std::filesystem::exists(pkg));
    CHECK_ERR(DatabaseBackup::createPackage(*db, pkg), ErrorCode::AlreadyExists);
    auto rr = DatabaseBackup::restorePackage(pkg, dir / "restored.daty");
    REQUIRE_OK(rr);
    auto restored = Database::open(dir / "restored.daty");
    REQUIRE_OK(restored);
    CHECK(*restored->openCollection("c")->count() == 500);
    // 손상된 패키지
    const auto bad = dir / "bad.tar.zst";
    std::filesystem::copy_file(pkg, bad);
    flipByte(bad, std::filesystem::file_size(bad) / 2);
    CHECK_FALSE(DatabaseBackup::restorePackage(bad, dir / "never.daty"));
    CHECK_FALSE(std::filesystem::exists(dir / "never.daty"));
}

TEST_CASE("backup overwrite refuses an open database and leaves it intact") {
    TempDir dir;
    auto db = Database::open(dir / "live.daty");
    REQUIRE_OK(db);
    fill(*db, 50, "a-");
    auto other = Database::open(dir / "other.daty");
    REQUIRE_OK(other);
    fill(*other, 50, "b-");
    REQUIRE_OK(other->checkpoint());
    // 열려 있는 데이터베이스 옆에는 -wal 이 있다 — 어느 쪽 검사든 거부해야 한다
    CHECK_FALSE(DatabaseBackup::create(*db, dir / "other.daty", BackupOptions{.overwrite = true}));
    auto c = other->openCollection("c");
    REQUIRE_OK(c);
    CHECK(c->get(keyFor(1))->starts_with("b-"));
    // WAL 이 없는 읽기 전용 열기: 잠금 검사가 막는다
    REQUIRE_OK(DatabaseBackup::create(*db, dir / "b.daty"));
    auto ro = Database::open(dir / "b.daty", DatabaseOptions{.mode = OpenMode::OpenExisting, .readOnly = true});
    REQUIRE_OK(ro);
    CHECK_ERR(DatabaseBackup::create(*db, dir / "b.daty", BackupOptions{.overwrite = true}), ErrorCode::Busy);
    for (auto& e : std::filesystem::directory_iterator(dir.path())) {
        CHECK(e.path().filename().string().find("tmp") == std::string::npos);
    }
}

TEST_CASE("backups taken while a writer commits are transaction-consistent") {
    TempDir dir;
    DatabaseOptions o;
    o.durability = Durability::NoSync;
    auto db = Database::open(dir / "live.daty", o);
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c");
    REQUIRE_OK(c);
    REQUIRE_OK(c->put("a", "0"));
    REQUIRE_OK(c->put("z", "0"));
    std::atomic<bool> stop{false};
    std::atomic<int> commits{0};
    std::thread writer([&] {
        for (int i = 1; !stop; ++i) {
            auto tx = db->beginWrite();
            if (!tx) {
                continue;
            }
            const auto v = std::to_string(i);
            // 두 키는 한 트랜잭션에서 항상 같은 값이다
            if (c->put(*tx, "a", v) && c->put(*tx, keyFor(i), valueFor(i, 200)) && c->put(*tx, "z", v) && tx->commit()) {
                ++commits;
            }
        }
    });
    int good = 0;
    for (int i = 0; i < 20; ++i) {
        const auto target = dir / ("b" + std::to_string(i) + ".daty");
        auto r = DatabaseBackup::create(*db, target);
        if (!r) {
            continue;
        }
        auto b = Database::open(target, DatabaseOptions{.mode = OpenMode::OpenExisting, .readOnly = true});
        if (!b) {
            continue;
        }
        auto bc = b->openCollection("c");
        if (!bc) {
            continue;
        }
        auto a = bc->get("a");
        auto z = bc->get("z");
        auto n = bc->count();
        // "a" = i 이면 레코드는 정확히 a · z · i 개
        if (a && z && n && *a == *z && *n == 2 + std::stoull(*a)) {
            ++good;
        }
    }
    stop = true;
    writer.join();
    CHECK(good == 20);
    CHECK(commits > 0);
}

#ifdef DATORYTA_TEST_ARCHIVE
TEST_CASE("backup package with a mismatching sha256 is rejected") {
    TempDir dir;
    auto db = Database::open(dir / "live.daty");
    REQUIRE_OK(db);
    fill(*db, 20, "x-");
    REQUIRE_OK(DatabaseBackup::create(*db, dir / "snap.daty"));
    // 형식은 올바르지만 해시가 다른 패키지를 직접 만든다
    const std::string manifest =
        "{\"format\":\"datoryta-backup\",\"formatVersion\":1,\"sha256\":\"" + std::string(64, '0') + "\"}\n";
    {
        auto w = archivoryta::ArchiveWriter::create(dir / "bad.tar.zst", archivoryta::ArchiveFormat::TarZstd);
        REQUIRE(w.has_value());
        REQUIRE(w->addBuffer("manifest.json", std::as_bytes(std::span(manifest))).has_value());
        REQUIRE(w->addFile(dir / "snap.daty", "database.daty").has_value());
        REQUIRE(w->finish().has_value());
    }
    CHECK_ERR(DatabaseBackup::restorePackage(dir / "bad.tar.zst", dir / "out.daty"), ErrorCode::ChecksumMismatch);
    CHECK_FALSE(std::filesystem::exists(dir / "out.daty"));
}
#endif
