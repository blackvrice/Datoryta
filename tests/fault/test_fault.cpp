// 장애 주입 · 손상 감지 시험 (같은 프로세스 — 프로세스 종료 시험은 crash/)

#include "support/TestSupport.hpp"

using namespace datoryta;
using namespace daty_test;

namespace {

DatabaseOptions faultOptions(const std::shared_ptr<FaultPlan>& plan) {
    DatabaseOptions o;
    o.backend = std::make_shared<FaultBackend>(plan);
    return o;
}

void commitRange(Database& db, int from, int to, std::string_view tag = "v") {
    auto c = db.openOrCreateCollection("c");
    REQUIRE_OK(c);
    auto tx = db.beginWrite();
    REQUIRE_OK(tx);
    for (int i = from; i < to; ++i) {
        REQUIRE_OK(c->put(*tx, keyFor(i), std::string(tag) + std::to_string(i)));
    }
    REQUIRE_OK(tx->commit());
}

u64 countOf(const std::filesystem::path& path) {
    auto db = Database::open(path);
    REQUIRE_OK(db);
    auto rep = db->verify();
    REQUIRE_OK(rep);
    CHECK_MESSAGE(rep->ok, (rep->issues.empty() ? std::string() : rep->issues[0].message));
    auto c = db->openCollection("c");
    REQUIRE_OK(c);
    return *c->count();
}

} // namespace

TEST_CASE("WAL write failure: commit fails, database refuses writes, reopen keeps committed data") {
    for (int mode = 0; mode < 3; ++mode) {
        CAPTURE(mode);
        TempDir dir;
        const auto path = dir / "f.daty";
        auto plan = std::make_shared<FaultPlan>();
        {
            auto db = Database::open(path, faultOptions(plan));
            REQUIRE_OK(db);
            commitRange(*db, 0, 100);
            plan->walOnly = true;
            if (mode == 0) {
                plan->failWriteAfter = 0;
            } else if (mode == 1) {
                plan->shortWriteAfter = 0;
            } else {
                plan->diskFullAfter = 0;
            }
            auto c = db->openCollection("c");
            REQUIRE_OK(c);
            auto tx = db->beginWrite();
            REQUIRE_OK(tx);
            for (int i = 100; i < 200; ++i) {
                REQUIRE_OK(c->put(*tx, keyFor(i), "x"));
            }
            auto s = tx->commit();
            REQUIRE_FALSE(s);
            CHECK((s.error().code == ErrorCode::IoError || s.error().code == ErrorCode::DiskFull));
            CHECK_FALSE(tx->isActive());
            // 실패 상태: 쓰기는 거부, 읽기는 된다
            CHECK_ERR(db->beginWrite(), ErrorCode::IoError);
            CHECK(*c->count() == 100);
            auto info = db->info();
            REQUIRE_OK(info);
            CHECK(info->failed);
            plan->reset();
        }
        CHECK(countOf(path) == 100);
    }
}

TEST_CASE("WAL sync failure: outcome is decided by recovery, consistently") {
    TempDir dir;
    const auto path = dir / "s.daty";
    auto plan = std::make_shared<FaultPlan>();
    {
        auto db = Database::open(path, faultOptions(plan));
        REQUIRE_OK(db);
        commitRange(*db, 0, 50);
        plan->walOnly = true;
        plan->failSyncAfter = 0;
        auto c = db->openCollection("c");
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        for (int i = 50; i < 80; ++i) {
            REQUIRE_OK(c->put(*tx, keyFor(i), "x"));
        }
        CHECK_ERR(tx->commit(), ErrorCode::IoError);
        plan->reset();
    }
    const u64 n = countOf(path);
    CHECK((n == 50 || n == 80)); // 기록은 됐지만 동기화가 실패했다 — 전부 또는 전무
}

TEST_CASE("data file failures during checkpoint keep the WAL as the source of truth") {
    TempDir dir;
    const auto path = dir / "cp.daty";
    auto plan = std::make_shared<FaultPlan>();
    {
        DatabaseOptions o = faultOptions(plan);
        o.walCheckpointSize = 0; // 자동 체크포인트 끔
        o.checkpointOnClose = false;
        auto db = Database::open(path, o);
        REQUIRE_OK(db);
        commitRange(*db, 0, 400);
        plan->dataOnly = true;
        plan->diskFullAfter = 3;
        auto s = db->checkpoint();
        REQUIRE_FALSE(s);
        CHECK(s.error().code == ErrorCode::DiskFull);
        plan->reset();
        plan->dataOnly = true;
        plan->failSyncAfter = 0;
        CHECK_FALSE(db->checkpoint());
        plan->reset();
    }
    CHECK(countOf(path) == 400);
}

TEST_CASE("read failures and short reads surface as errors") {
    TempDir dir;
    const auto path = dir / "r.daty";
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        commitRange(*db, 0, 2000);
    }
    auto plan = std::make_shared<FaultPlan>();
    DatabaseOptions o = faultOptions(plan);
    o.cacheSize = 16 * 4096;
    auto db = Database::open(path, o);
    REQUIRE_OK(db);
    auto c = db->openCollection("c");
    REQUIRE_OK(c);
    plan->dataOnly = true;
    plan->failReadAfter = 0;
    auto r = c->scan();
    REQUIRE_FALSE(r);
    CHECK(r.error().code == ErrorCode::IoError);
    plan->reset();
    plan->dataOnly = true;
    plan->shortReadAfter = 0;
    auto r2 = c->scan();
    REQUIRE_FALSE(r2);
    CHECK((r2.error().code == ErrorCode::Corrupted || r2.error().code == ErrorCode::IoError));
    plan->reset();
    auto r3 = c->scan();
    REQUIRE_OK(r3);
    CHECK(r3->size() == 2000);
}

TEST_CASE("corrupted data page is detected, not silently returned") {
    TempDir dir;
    const auto path = dir / "cor.daty";
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        commitRange(*db, 0, 3000);
    }
    // 페이지 5 안의 바이트 하나
    flipByte(path, 5 * 4096 + 2000);
    auto db = Database::open(path);
    REQUIRE_OK(db);
    auto rep = db->verify();
    REQUIRE_OK(rep);
    CHECK_FALSE(rep->ok);
    CHECK_FALSE(rep->issues.empty());
    auto c = db->openCollection("c");
    REQUIRE_OK(c);
    auto all = c->scan();
    REQUIRE_FALSE(all);
    CHECK((all.error().code == ErrorCode::ChecksumMismatch || all.error().code == ErrorCode::Corrupted));
}

TEST_CASE("corrupted header is rejected and the file is left untouched") {
    TempDir dir;
    const auto path = dir / "h.daty";
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        commitRange(*db, 0, 10);
    }
    flipByte(path, 40);
    const auto before = readAll(path);
    auto db = Database::open(path);
    REQUIRE_FALSE(db);
    CHECK((db.error().code == ErrorCode::ChecksumMismatch || db.error().code == ErrorCode::Corrupted));
    CHECK(readAll(path) == before);
    // 매직이 다르면 형식 오류
    flipByte(path, 1);
    CHECK_ERR(Database::open(path), ErrorCode::UnsupportedFormat);
}

TEST_CASE("corrupted WAL tail: committed prefix is recovered, the rest is preserved") {
    TempDir dir;
    const auto path = dir / "w.daty";
    DatabaseOptions o;
    o.checkpointOnClose = false;
    o.walCheckpointSize = 0;
    {
        auto db = Database::open(path, o);
        REQUIRE_OK(db);
        commitRange(*db, 0, 10, "a");
        commitRange(*db, 10, 20, "b");
        commitRange(*db, 20, 30, "c");
    }
    const auto wal = walOf(path);
    REQUIRE(std::filesystem::exists(wal));
    const auto size = std::filesystem::file_size(wal);
    flipByte(wal, size - 10); // 마지막 커밋 기록 안
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        auto rep = db->recoveryReport();
        CHECK(rep.performed);
        CHECK(rep.transactionsApplied >= 2);
        CHECK(rep.discardedBytes > 0);
        CHECK_FALSE(rep.preservedWalPath.empty());
        auto c = db->openCollection("c");
        REQUIRE_OK(c);
        CHECK(*c->count() == 20);
        auto v = db->verify();
        REQUIRE_OK(v);
        CHECK(v->ok);
    }
    // 복구는 반복해도 같은 결과
    CHECK(countOf(path) == 20);
    CHECK(countOf(path) == 20);
}

TEST_CASE("read-only open applies the WAL in memory only") {
    TempDir dir;
    const auto path = dir / "row.daty";
    DatabaseOptions o;
    o.checkpointOnClose = false;
    o.walCheckpointSize = 0;
    {
        auto db = Database::open(path, o);
        REQUIRE_OK(db);
        commitRange(*db, 0, 100);
    }
    const auto dataBefore = readAll(path);
    const auto walBefore = readAll(walOf(path));
    {
        auto db = Database::open(path, DatabaseOptions{.mode = OpenMode::OpenExisting, .readOnly = true});
        REQUIRE_OK(db);
        CHECK(db->recoveryReport().appliedInMemoryOnly);
        CHECK(*db->openCollection("c")->count() == 100);
        auto v = db->verify();
        REQUIRE_OK(v);
        CHECK(v->ok);
    }
    CHECK(readAll(path) == dataBefore);
    CHECK(readAll(walOf(path)) == walBefore);
}

TEST_CASE("transaction size limit fails the transaction") {
    DatabaseOptions o;
    o.limits.maxTransactionSize = 64 * 1024; // 16 페이지
    auto db = Database::openInMemory(o);
    REQUIRE_OK(db);
    auto c = db->createCollection("c");
    REQUIRE_OK(c);
    auto tx = db->beginWrite();
    REQUIRE_OK(tx);
    Status last;
    for (int i = 0; i < 5000 && last; ++i) {
        last = c->put(*tx, keyFor(i), valueFor(i, 200));
    }
    REQUIRE_FALSE(last);
    CHECK(last.error().code == ErrorCode::LimitExceeded);
    CHECK(tx->isFailed());
    CHECK_ERR(c->put(*tx, "x", "y"), ErrorCode::TransactionFailed);
    CHECK_ERR(tx->commit(), ErrorCode::TransactionFailed);
    CHECK(*c->count() == 0);
    // 다음 트랜잭션은 정상
    REQUIRE_OK(c->put("ok", "1"));
}

TEST_CASE("database size limit") {
    DatabaseOptions o;
    o.limits.maxDatabaseSize = 40 * 4096;
    auto db = Database::openInMemory(o);
    REQUIRE_OK(db);
    auto c = db->createCollection("c");
    REQUIRE_OK(c);
    Status last;
    for (int i = 0; i < 1000 && last; ++i) {
        last = c->put(keyFor(i), valueFor(i, 1000));
    }
    REQUIRE_FALSE(last);
    CHECK(last.error().code == ErrorCode::LimitExceeded);
    auto v = db->verify();
    REQUIRE_OK(v);
    CHECK(v->ok);
}
