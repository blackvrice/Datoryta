// 프로세스 비정상 종료 시험의 자식 프로세스. tests/crash/test_crash.cpp 가 실행한다.
//
//   crash_worker <db> <mode> <point> <hit> <transactions> <tornBytes>
//   mode: write   — 트랜잭션을 차례로 커밋한다 (커밋이 성공할 때마다 <db>.progress 에 번호를 적는다)
//         nocheck — write 와 같지만 끝에 닫지 않고 즉시 끝낸다 (체크포인트 없이 WAL 이 남는다)
//         recover — 열기만 한다 (복구 단계의 종료 지점 시험)
// point 가 hit 번째로 불리면 즉시 _Exit(42) — 소멸자 · 버퍼 비우기 · 닫기 없이 프로세스가 끝난다.
// (운영체제 페이지 캐시에 이미 들어간 쓰기는 남는다 — 이 시험은 프로세스 장애를 흉내 낸다. 전원 장애는 docs/Durability.md)

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <datoryta/Datoryta.hpp>

#include "core/TestHooks.hpp"

namespace {

const char* g_point = "";
long g_hit = 0;
long g_seen = 0;

void hook(const char* point) {
    if (std::strcmp(point, g_point) == 0 && ++g_seen == g_hit) {
        std::fprintf(stderr, "crash_worker: exiting at %s (hit %ld)\n", point, g_hit);
        std::fflush(stderr);
        std::_Exit(42);
    }
}

std::string key(long tx, int j) { return "t" + std::to_string(tx) + "-" + std::to_string(j); }
std::string value(long tx, int j) { return std::string(static_cast<size_t>(40 + (tx * 31 + j) % 300), static_cast<char>('a' + (tx + j) % 26)); }

} // namespace

int main(int argc, char** argv) {
    if (argc != 7) {
        std::fprintf(stderr, "usage: crash_worker <db> <mode> <point> <hit> <transactions> <tornBytes>\n");
        return 2;
    }
    const std::string path = argv[1];
    const std::string mode = argv[2];
    g_point = argv[3];
    g_hit = std::strtol(argv[4], nullptr, 10);
    const long transactions = std::strtol(argv[5], nullptr, 10);
    const long torn = std::strtol(argv[6], nullptr, 10);
    namespace dt = datoryta::detail::testing;
    dt::g_crashHook.store(&hook);

    datoryta::DatabaseOptions o;
    o.walCheckpointSize = 48 * 1024; // 체크포인트가 여러 번 일어난다
    o.cacheSize = 24 * 4096;         // dirty 페이지 교체 (WAL 규칙) 경로
    auto db = datoryta::Database::open(path, o);
    if (!db) {
        std::fprintf(stderr, "open failed: %s\n", db.error().describe().c_str());
        return 3;
    }
    if (mode == "recover") {
        return 0;
    }
    auto c = db->openOrCreateCollection("c");
    if (!c) {
        std::fprintf(stderr, "collection failed: %s\n", c.error().describe().c_str());
        return 3;
    }
    for (long t = 1; t <= transactions; ++t) {
        auto tx = db->beginWrite();
        if (!tx) {
            return 4;
        }
        for (int j = 0; j < 20; ++j) {
            if (!c->put(*tx, key(t, j), value(t, j))) {
                return 5;
            }
        }
        // 앞 트랜잭션의 키 일부를 지운다 (해제 · 재사용 경로)
        if (t > 3) {
            (void)c->erase(*tx, key(t - 3, 19));
        }
        if (!c->put(*tx, "counter", std::to_string(t))) {
            return 5;
        }
        if (t == transactions / 2 && torn > 0) {
            dt::g_tornWriteBytes.store(torn);
        }
        if (auto s = tx->commit(); !s) {
            std::fprintf(stderr, "commit failed: %s\n", s.error().describe().c_str());
            return 6;
        }
        // 커밋 성공을 알린 뒤에만 기록한다
        if (FILE* f = std::fopen((path + ".progress").c_str(), "ab")) {
            std::fprintf(f, "%ld\n", t);
            std::fclose(f);
        }
    }
    if (mode == "nocheck") {
        std::_Exit(0);
    }
    if (auto s = db->close(); !s) {
        return 7;
    }
    return 0;
}
