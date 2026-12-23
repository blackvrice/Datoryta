// 결정론적 변형 입력 (fuzz smoke): 실제 데이터베이스 · WAL 파일을 무작위로 바꿔 열고 검증 · 순회한다.
// 기대: 오류를 돌려줄 뿐 멈추거나 · 경계를 넘거나 · 끝없이 돌지 않는다 (ASan/UBSan 빌드에서 의미가 크다).
// libFuzzer 대상은 DATORYTA_BUILD_FUZZERS (Clang) — tests/fuzz/fuzz_open.cpp

#include "support/TestSupport.hpp"

using namespace datoryta;
using namespace daty_test;

namespace {

void exercise(const std::filesystem::path& path, bool readOnly) {
    DatabaseOptions o;
    o.mode = OpenMode::OpenExisting;
    o.readOnly = readOnly;
    o.preserveDiscardedWal = false;
    auto db = Database::open(path, o);
    if (!db) {
        return;
    }
    (void)db->verify();
    auto list = db->listCollections();
    if (!list) {
        return;
    }
    for (const auto& ci : *list) {
        auto c = db->openCollection(ci.name);
        if (!c) {
            continue;
        }
        (void)c->scan();
        ScanOptions r;
        r.reverse = true;
        (void)c->scan(r);
        (void)c->get(keyFor(10));
        if (!readOnly) {
            (void)c->put(keyFor(5), "new");
            (void)c->erase(keyFor(6));
        }
    }
    (void)db->statistics();
}

std::filesystem::path makeSeed(const TempDir& dir, bool keepWal) {
    const auto path = dir / "seed.daty";
    DatabaseOptions o;
    o.checkpointOnClose = !keepWal;
    o.walCheckpointSize = 0;
    auto db = Database::open(path, o);
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c");
    REQUIRE_OK(c);
    auto d = db->openOrCreateCollection("d");
    REQUIRE_OK(d);
    auto tx = db->beginWrite();
    REQUIRE_OK(tx);
    for (int i = 0; i < 600; ++i) {
        REQUIRE_OK(c->put(*tx, keyFor(i), valueFor(i, i % 100 == 0 ? 6000 : 30)));
    }
    REQUIRE_OK(d->put(*tx, "x", "y"));
    REQUIRE_OK(tx->commit());
    return path;
}

} // namespace

TEST_CASE("fuzz smoke: mutated database files") {
    TempDir dir;
    const auto seed = makeSeed(dir, false);
    const auto original = readAll(seed);
    std::mt19937_64 g(1234);
    const auto target = dir / "mut.daty";
    for (int round = 0; round < 250; ++round) {
        auto data = original;
        const int edits = 1 + static_cast<int>(g() % 8);
        for (int e = 0; e < edits; ++e) {
            const usize at = g() % data.size();
            switch (g() % 4) {
            case 0:
                data[at] = static_cast<char>(g());
                break;
            case 1: // 페이지 헤더 영역
                data[(at / 4096) * 4096 + g() % 64] = static_cast<char>(g());
                break;
            case 2: // 노드 헤더 (셀 수 · 링크)
                data[(at / 4096) * 4096 + 24 + g() % 32] = static_cast<char>(g());
                break;
            default:
                data.resize(std::max<usize>(1, data.size() - g() % 4096));
            }
        }
        std::filesystem::remove(target);
        std::filesystem::remove(walOf(target));
        writeAll(target, data);
        exercise(target, round % 3 == 0);
    }
}

TEST_CASE("fuzz smoke: mutated WAL files") {
    TempDir dir;
    const auto seed = makeSeed(dir, true);
    const auto data0 = readAll(seed);
    const auto wal0 = readAll(walOf(seed));
    REQUIRE(wal0.size() > 64);
    std::mt19937_64 g(99);
    const auto target = dir / "mutw.daty";
    for (int round = 0; round < 200; ++round) {
        auto wal = wal0;
        const int edits = 1 + static_cast<int>(g() % 6);
        for (int e = 0; e < edits; ++e) {
            const usize at = g() % wal.size();
            if (g() % 5 == 0) {
                wal.resize(at);
                if (wal.empty()) {
                    break;
                }
            } else {
                wal[at] = static_cast<char>(g());
            }
        }
        std::filesystem::remove(target);
        std::filesystem::remove(walOf(target));
        writeAll(target, data0);
        writeAll(walOf(target), wal);
        exercise(target, round % 2 == 0);
    }
}
