// 속성 기반 시험: 무작위 연산을 std::map 참조 모델과 비교한다 (다시 열기 · 롤백 · 검증 포함)

#include "support/TestSupport.hpp"

#include <algorithm>
#include <map>

using namespace datoryta;
using namespace daty_test;

namespace {

std::string randomKey(std::mt19937_64& g, int space) {
    const u64 n = g() % static_cast<u64>(space);
    switch (g() % 4) {
    case 0:
        return keyFor(n);
    case 1:
        return encodeU64Key(n * 2654435761u);
    case 2:
        return "p/" + std::to_string(n % 50) + "/" + std::to_string(n);
    default: {
        std::string k(1 + g() % 40, '\0');
        std::mt19937_64 kg(n);
        for (auto& ch : k) {
            ch = static_cast<char>(kg());
        }
        return k;
    }
    }
}

std::string randomValue(std::mt19937_64& g) {
    const u64 kind = g() % 20;
    usize size = kind == 0 ? 6000 + g() % 20000 : (kind == 1 ? 0 : g() % 300);
    std::string v(size, '\0');
    const char base = static_cast<char>('a' + g() % 26);
    for (usize i = 0; i < size; ++i) {
        v[i] = (g() % 4 == 0) ? static_cast<char>(g()) : base;
    }
    return v;
}

void compareAll(Collection& c, const std::map<std::string, std::string>& model) {
    auto all = c.scan();
    REQUIRE_OK(all);
    REQUIRE(all->size() == model.size());
    auto it = model.begin();
    for (const auto& r : *all) {
        REQUIRE(r.key == it->first);
        REQUIRE(r.value == it->second);
        ++it;
    }
    CHECK(*c.count() == model.size());
}

void run(u64 seed, int steps, DatabaseOptions options, bool reopen, CollectionOptions copts = {}) {
    CAPTURE(seed);
    TempDir dir;
    const auto path = dir / "prop.daty";
    std::mt19937_64 g(seed);
    std::map<std::string, std::string> model;
    auto db = Database::open(path, options);
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c", copts);
    REQUIRE_OK(c);
    for (int step = 0; step < steps; ++step) {
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        auto pending = model;
        const int ops = 1 + static_cast<int>(g() % 60);
        for (int o = 0; o < ops; ++o) {
            const auto k = randomKey(g, 3000);
            switch (g() % 10) {
            case 0:
            case 1:
            case 2:
            case 3: {
                auto v = randomValue(g);
                REQUIRE_OK(c->put(*tx, k, v));
                pending[k] = v;
                break;
            }
            case 4: {
                auto v = randomValue(g);
                auto s = c->insert(*tx, k, v);
                if (pending.contains(k)) {
                    CHECK_ERR(s, ErrorCode::AlreadyExists);
                } else {
                    REQUIRE_OK(s);
                    pending[k] = v;
                }
                break;
            }
            case 5:
            case 6: {
                auto e = c->erase(*tx, k);
                REQUIRE_OK(e);
                CHECK(*e == (pending.erase(k) == 1));
                break;
            }
            case 7: {
                auto f = c->find(*tx, k);
                REQUIRE_OK(f);
                auto it = pending.find(k);
                CHECK(f->has_value() == (it != pending.end()));
                if (f->has_value() && it != pending.end()) {
                    CHECK(**f == it->second);
                }
                break;
            }
            case 8: {
                // 범위 검색 비교
                auto a = randomKey(g, 3000);
                auto b = randomKey(g, 3000);
                if (b < a) {
                    std::swap(a, b);
                }
                auto r = c->scanRange(*tx, a, b, 0);
                REQUIRE_OK(r);
                auto lo = pending.lower_bound(a);
                auto hi = pending.lower_bound(b);
                REQUIRE(r->size() == static_cast<usize>(std::distance(lo, hi)));
                for (const auto& rec : *r) {
                    REQUIRE(rec.key == lo->first);
                    ++lo;
                }
                break;
            }
            default: {
                // 역순 접두사
                ScanOptions so;
                so.prefix = "p/" + std::to_string(g() % 50) + "/";
                so.reverse = true;
                auto r = c->scan(*tx, so);
                REQUIRE_OK(r);
                std::vector<std::string> expect;
                for (auto it = pending.lower_bound(so.prefix); it != pending.end() && it->first.starts_with(so.prefix);
                     ++it) {
                    expect.push_back(it->first);
                }
                std::reverse(expect.begin(), expect.end());
                REQUIRE(r->size() == expect.size());
                for (usize i = 0; i < expect.size(); ++i) {
                    REQUIRE((*r)[i].key == expect[i]);
                }
            }
            }
        }
        if (g() % 7 == 0) {
            tx->rollback();
        } else {
            REQUIRE_OK(tx->commit());
            model = std::move(pending);
        }
        if (step % 25 == 24) {
            compareAll(*c, model);
            auto rep = db->verify();
            REQUIRE_OK(rep);
            REQUIRE_MESSAGE(rep->ok, (rep->issues.empty() ? std::string() : rep->issues[0].message));
            CHECK(rep->unreferencedPages == 0);
        }
        if (reopen && step % 40 == 39) {
            REQUIRE_OK(db->close());
            db = Database::open(path, options);
            REQUIRE_OK(db);
            c = db->openCollection("c");
            REQUIRE_OK(c);
        }
    }
    compareAll(*c, model);
    REQUIRE_OK(db->close());
    auto again = Database::open(path, options);
    REQUIRE_OK(again);
    auto c2 = again->openCollection("c");
    REQUIRE_OK(c2);
    compareAll(*c2, model);
    auto rep = again->verify();
    REQUIRE_OK(rep);
    CHECK(rep->ok);
}

} // namespace

TEST_CASE("property: random operations match std::map (4 KiB pages)") {
    for (u64 seed : {1u, 2u, 3u}) {
        run(seed, 160, DatabaseOptions{}, true);
    }
}

TEST_CASE("property: small cache, frequent checkpoints, no-sync") {
    DatabaseOptions o;
    o.cacheSize = 32 * 4096;
    o.walCheckpointSize = 128 * 1024;
    o.durability = Durability::NoSync;
    run(11, 160, o, true);
}

TEST_CASE("property: 8 KiB and 64 KiB pages") {
    DatabaseOptions o;
    o.pageSize = 8192;
    run(21, 100, o, true);
    o.pageSize = 65536;
    run(22, 60, o, false);
}

TEST_CASE("property: compressed collection") {
    if (!isCompressionSupported(ValueCompression::Zstd)) {
        return;
    }
    run(31, 100, DatabaseOptions{}, true, CollectionOptions{.compression = ValueCompression::Zstd});
}

// 회귀: 오른쪽 형제가 부족해졌는데 왼쪽 형제와 합치면 한 페이지를 넘는 경우 (1M 벤치마크 삭제에서 발견 —
// 합치기를 포기하고 쓴 노드가 이미 옮겨진 (빈) 키를 담고 있었다). 큰 셀 (페이지당 셀 3~5 개) 로 자주 만든다.
TEST_CASE("property: rebalance when siblings cannot merge (large cells)") {
    TempDir dir;
    auto db = Database::create(dir.path() / "rebalance.daty");
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c");
    REQUIRE_OK(c);
    std::map<std::string, std::string> model;
    for (u64 seed : {101u, 102u, 103u, 104u}) {
        std::mt19937_64 g(seed);
        for (int round = 0; round < 40; ++round) {
            auto tx = db->beginWrite();
            REQUIRE_OK(tx);
            for (int op = 0; op < 60; ++op) {
                // 긴 키: 내부 노드 팬아웃이 작아 "부모의 마지막 자식" 이 자주 부족해진다
                const std::string k = keyFor(g() % 600) + std::string(180 + g() % 40, 'k');
                if (g() % 3 == 0) {
                    auto r = c->erase(*tx, k);
                    REQUIRE_OK(r);
                    CHECK(*r == (model.erase(k) == 1));
                } else {
                    std::string v(600 + g() % 700, static_cast<char>('a' + g() % 26));
                    REQUIRE_OK(c->put(*tx, k, v));
                    model[k] = v;
                }
            }
            REQUIRE_OK(tx->commit());
        }
        // 무작위 순서로 대부분 지워 부족한 노드를 많이 만든다 (왼쪽 형제는 아직 꽉 찬 채로)
        std::vector<std::string> keys;
        for (const auto& [k, v] : model) {
            keys.push_back(k);
        }
        std::shuffle(keys.begin(), keys.end(), g);
        keys.resize(keys.size() * 4 / 5);
        for (usize start = 0; start < keys.size(); start += 7) {
            auto tx = db->beginWrite();
            REQUIRE_OK(tx);
            for (usize i = start; i < std::min(keys.size(), start + 7); ++i) {
                auto r = c->erase(*tx, keys[i]);
                REQUIRE_OK(r);
                CHECK(*r);
                model.erase(keys[i]);
            }
            REQUIRE_OK(tx->commit());
        }
        auto rep = db->verify();
        REQUIRE_OK(rep);
        CHECK(rep->ok);
        auto all = c->scan();
        REQUIRE_OK(all);
        REQUIRE(all->size() == model.size());
        auto m = model.begin();
        for (const auto& r : *all) {
            CHECK(r.key == m->first);
            CHECK(r.value == m->second);
            ++m;
        }
    }
}
