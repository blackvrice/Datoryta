// 프로세스 비정상 종료 복구 시험: 자식 프로세스 (crash_worker) 를 각 쓰기 단계에서 끝내고 다시 연다.
//
// 확인: (1) 커밋 성공을 알린 트랜잭션은 모두 남는다 (2) 진행 중이던 트랜잭션은 전부 있거나 전부 없다
//       (3) 무결성 검사 통과 (4) 다시 열어도 (복구를 반복해도) 같은 상태

#include "support/TestSupport.hpp"

#include <fstream>

#ifndef _WIN32
#include <sys/wait.h>
#endif

using namespace datoryta;
using namespace daty_test;

namespace {

int runWorker(const std::filesystem::path& db, std::string_view mode, std::string_view point, int hit, int txs,
              int torn = 0) {
    std::string cmd = std::string("\"") + DATORYTA_CRASH_WORKER + "\" \"" + db.string() + "\" " + std::string(mode) +
                      " " + std::string(point) + " " + std::to_string(hit) + " " + std::to_string(txs) + " " +
                      std::to_string(torn);
#ifdef _WIN32
    cmd = "\"" + cmd + "\""; // cmd.exe 의 따옴표 규칙
    const int rc = std::system(cmd.c_str());
#else
    const int st = std::system(cmd.c_str());
    const int rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
    return rc;
}

long lastProgress(const std::filesystem::path& db) {
    std::ifstream f(db.string() + ".progress");
    long last = 0, v = 0;
    while (f >> v) {
        last = v;
    }
    return last;
}

std::string key(long tx, int j) { return "t" + std::to_string(tx) + "-" + std::to_string(j); }
std::string value(long tx, int j) {
    return std::string(static_cast<size_t>(40 + (tx * 31 + j) % 300), static_cast<char>('a' + (tx + j) % 26));
}

// 상태 확인 — 확인한 counter 를 돌려준다
long checkState(const std::filesystem::path& path, long acknowledged) {
    auto db = Database::open(path);
    REQUIRE_OK(db);
    auto rep = db->verify();
    REQUIRE_OK(rep);
    REQUIRE_MESSAGE(rep->ok, (rep->issues.empty() ? std::string() : rep->issues[0].message));
    auto colls = db->listCollections();
    REQUIRE_OK(colls);
    if (colls->empty()) {
        CHECK(acknowledged == 0);
        return 0;
    }
    auto c = db->openCollection("c");
    REQUIRE_OK(c);
    auto counter = c->find("counter");
    REQUIRE_OK(counter);
    const long n = counter->has_value() ? std::stol(**counter) : 0;
    CHECK(n >= acknowledged);     // 알린 커밋은 잃지 않는다
    CHECK(n <= acknowledged + 1); // 진행 중이던 하나만 더 있을 수 있다
    u64 expected = counter->has_value() ? 1 : 0; // counter
    for (long t = 1; t <= n + 1; ++t) {
        for (int j = 0; j < 20; ++j) {
            const bool erasedLater = (j == 19 && t + 3 <= n);
            auto v = c->find(key(t, j));
            REQUIRE_OK(v);
            if (t <= n && !erasedLater) {
                REQUIRE_MESSAGE(v->has_value(), key(t, j));
                CHECK(**v == value(t, j));
                ++expected;
            } else {
                CHECK_FALSE(v->has_value()); // 커밋되지 않은 트랜잭션의 흔적이 없다 (원자성)
            }
        }
    }
    CHECK(*c->count() == expected);
    return n;
}

} // namespace

TEST_CASE("crash at every write stage preserves committed transactions") {
    const char* points[] = {"wal.before_write", "wal.after_write",          "wal.before_sync",
                            "wal.after_sync",   "commit.after_install",     "checkpoint.before_flush",
                            "data.before_page_write", "checkpoint.page_written", "checkpoint.after_flush_sync",
                            "checkpoint.after_header_sync", "checkpoint.after_wal_reset"};
    for (const char* point : points) {
        int crashes = 0;
        for (int hit : {1, 3, 9}) {
            const std::string pointName = point;
            CAPTURE(pointName);
            CAPTURE(hit);
            TempDir dir;
            const auto path = dir / "crash.daty";
            const int rc = runWorker(path, "write", point, hit, 60);
            REQUIRE((rc == 42 || rc == 0));
            crashes += rc == 42 ? 1 : 0;
            const long ack = lastProgress(path);
            const long n = checkState(path, ack);
            // 복구를 반복해도 같다
            CHECK(checkState(path, ack) == n);
            // 이어서 쓸 수 있다
            const int rc2 = runWorker(path, "write", "none", 0, 3);
            CHECK(rc2 == 0);
        }
        CHECK_MESSAGE(crashes > 0, point);
    }
}

TEST_CASE("torn WAL writes (partial commit records) are discarded") {
    for (int torn : {1, 31, 33, 100, 4200, 9000}) {
        CAPTURE(torn);
        TempDir dir;
        const auto path = dir / "torn.daty";
        const int rc = runWorker(path, "write", "wal.torn_write", 1, 40, torn);
        REQUIRE(rc == 42);
        const long ack = lastProgress(path);
        const long n = checkState(path, ack);
        CHECK(n == ack); // 찢어진 커밋은 적용되지 않는다
        CHECK(checkState(path, ack) == n);
    }
}

TEST_CASE("crash during recovery is repeatable") {
    for (const char* point : {"recovery.after_apply", "recovery.after_header_sync"}) {
        const std::string pointName = point;
        CAPTURE(pointName);
        TempDir dir;
        const auto path = dir / "rec.daty";
        // WAL 에 커밋이 남은 채로 끝난다 (체크포인트 크기 아래에서)
        REQUIRE(runWorker(path, "nocheck", "none", 0, 8) == 0);
        const long ack = lastProgress(path);
        REQUIRE(std::filesystem::file_size(walOf(path)) > 64);
        const int rc = runWorker(path, "recover", point, 1, 0);
        CHECK(rc == 42);
        CHECK(checkState(path, ack) == ack);
        CHECK(checkState(path, ack) == ack);
    }
}
