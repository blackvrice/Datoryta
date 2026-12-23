// 통합 시험: 데이터베이스 수명 · 트랜잭션 · 컬렉션 · 검색 · 다시 열기

#include "support/TestSupport.hpp"

#include <thread>

using namespace datoryta;
using namespace daty_test;

TEST_CASE("create, put, get, reopen") {
    TempDir dir;
    const auto path = dir / "app.daty";
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        auto users = db->openOrCreateCollection("users");
        REQUIRE_OK(users);
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        REQUIRE_OK(users->put(*tx, "user_0001", "Player"));
        REQUIRE_OK(users->put(*tx, "user_0002", "Second"));
        REQUIRE_OK(tx->commit());
        auto v = users->get("user_0001");
        REQUIRE_OK(v);
        CHECK(*v == "Player");
        REQUIRE_OK(db->close());
    }
    CHECK(std::filesystem::exists(path));
    {
        auto db = Database::open(path, DatabaseOptions{.mode = OpenMode::OpenExisting});
        REQUIRE_OK(db);
        auto users = db->openCollection("users");
        REQUIRE_OK(users);
        CHECK(*users->get("user_0002") == "Second");
        CHECK(*users->count() == 2);
        auto rep = db->verify();
        REQUIRE_OK(rep);
        CHECK(rep->ok);
    }
}

TEST_CASE("open modes and file checks") {
    TempDir dir;
    const auto path = dir / "m.daty";
    CHECK_ERR(Database::open(path, DatabaseOptions{.mode = OpenMode::OpenExisting}), ErrorCode::NotFound);
    {
        auto db = Database::create(path);
        REQUIRE_OK(db);
    }
    CHECK_ERR(Database::create(path), ErrorCode::AlreadyExists);
    // 데이터베이스가 아닌 파일
    const auto junk = dir / "junk.daty";
    writeAll(junk, std::vector<char>(8192, 'x'));
    CHECK_ERR(Database::open(junk), ErrorCode::UnsupportedFormat);
    const auto empty = dir / "empty.daty";
    writeAll(empty, {});
    CHECK_ERR(Database::open(empty), ErrorCode::UnsupportedFormat);
    // 데이터베이스 없이 남은 WAL — 새로 만들지 않는다
    const auto orphan = dir / "orphan.daty";
    writeAll(walOf(orphan), std::vector<char>(100, 'w'));
    CHECK_ERR(Database::open(orphan), ErrorCode::AlreadyExists);
    CHECK_FALSE(std::filesystem::exists(orphan));
}

TEST_CASE("page sizes") {
    for (u32 ps : {4096u, 8192u, 16384u, 32768u, 65536u}) {
        CAPTURE(ps);
        TempDir dir;
        const auto path = dir / "p.daty";
        {
            DatabaseOptions o;
            o.pageSize = ps;
            auto db = Database::open(path, o);
            REQUIRE_OK(db);
            auto c = db->openOrCreateCollection("c");
            REQUIRE_OK(c);
            auto tx = db->beginWrite();
            REQUIRE_OK(tx);
            for (u64 i = 0; i < 3000; ++i) {
                REQUIRE_OK(c->put(*tx, keyFor(i), valueFor(i, i % 7 == 0 ? 3000 : 20)));
            }
            REQUIRE_OK(tx->commit());
        }
        // 다시 열 때 페이지 크기는 파일이 정한다
        auto db = Database::open(path, DatabaseOptions{.mode = OpenMode::OpenExisting});
        REQUIRE_OK(db);
        auto info = db->info();
        REQUIRE_OK(info);
        CHECK(info->pageSize == ps);
        auto c = db->openCollection("c");
        REQUIRE_OK(c);
        CHECK(*c->count() == 3000);
        CHECK(*c->get(keyFor(2100)) == valueFor(2100, 3000));
        auto rep = db->verify();
        REQUIRE_OK(rep);
        CHECK(rep->ok);
    }
    TempDir dir;
    DatabaseOptions bad;
    bad.pageSize = 2048;
    CHECK_ERR(Database::open(dir / "bad.daty", bad), ErrorCode::InvalidArgument);
}

TEST_CASE("rollback discards changes and RAII rolls back") {
    TempDir dir;
    auto db = Database::open(dir / "r.daty");
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c");
    REQUIRE_OK(c);
    REQUIRE_OK(c->put("a", "1"));
    {
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        REQUIRE_OK(c->put(*tx, "a", "2"));
        REQUIRE_OK(c->put(*tx, "b", "3"));
        CHECK(*c->get(*tx, "a") == "2"); // 자기 변경을 본다
        tx->rollback();
        CHECK_FALSE(tx->isActive());
        CHECK_ERR(tx->commit(), ErrorCode::InvalidState);
    }
    CHECK(*c->get("a") == "1");
    CHECK_ERR(c->get("b"), ErrorCode::NotFound);
    {
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        REQUIRE_OK(c->put(*tx, "z", "9"));
    } // 소멸 = rollback
    CHECK_FALSE(*c->contains("z"));
    // 쓰기 잠금이 풀렸다
    auto tx = db->beginWrite();
    REQUIRE_OK(tx);
    tx->rollback();
}

TEST_CASE("put modes, erase, batch, clear") {
    auto db = Database::openInMemory();
    REQUIRE_OK(db);
    auto c = db->createCollection("c");
    REQUIRE_OK(c);
    auto tx = db->beginWrite();
    REQUIRE_OK(tx);
    REQUIRE_OK(c->insert(*tx, "k", "v1"));
    CHECK_ERR(c->insert(*tx, "k", "v2"), ErrorCode::AlreadyExists);
    CHECK_FALSE(tx->isFailed()); // 모드 위반은 트랜잭션을 망가뜨리지 않는다
    CHECK_ERR(c->update(*tx, "missing", "x"), ErrorCode::NotFound);
    REQUIRE_OK(c->update(*tx, "k", "v3"));
    CHECK(*c->get(*tx, "k") == "v3");
    CHECK_ERR(c->put(*tx, "", "x"), ErrorCode::InvalidArgument);
    CHECK_ERR(c->put(*tx, std::string(2000, 'k'), "x"), ErrorCode::LimitExceeded);
    std::vector<std::string> keys, values;
    for (int i = 0; i < 500; ++i) {
        keys.push_back(keyFor(i));
        values.push_back(valueFor(i));
    }
    std::vector<KeyValue> items;
    for (int i = 0; i < 500; ++i) {
        items.push_back(KeyValue{keys[i], values[i]});
    }
    REQUIRE_OK(c->putBatch(*tx, items));
    CHECK(*c->count(*tx) == 501);
    std::vector<BytesView> del{keys[0], keys[1], "nope"};
    auto n = c->eraseBatch(*tx, del);
    REQUIRE_OK(n);
    CHECK(*n == 2);
    auto e = c->erase(*tx, keys[2]);
    REQUIRE_OK(e);
    CHECK(*e);
    e = c->erase(*tx, keys[2]);
    REQUIRE_OK(e);
    CHECK_FALSE(*e);
    REQUIRE_OK(tx->commit());
    CHECK(*c->count() == 498);
    auto tx2 = db->beginWrite();
    REQUIRE_OK(tx2);
    REQUIRE_OK(c->clear(*tx2));
    CHECK(*c->count(*tx2) == 0);
    REQUIRE_OK(tx2->commit());
    CHECK(*c->count() == 0);
    auto rep = db->verify();
    REQUIRE_OK(rep);
    CHECK(rep->ok);
    CHECK(rep->unreferencedPages == 0);
}

TEST_CASE("collections: create, list, rename, drop are transactional") {
    TempDir dir;
    const auto path = dir / "c.daty";
    auto db = Database::open(path);
    REQUIRE_OK(db);
    REQUIRE_OK(db->createCollection("a"));
    REQUIRE_OK(db->createCollection("b"));
    CHECK_ERR(db->createCollection("a"), ErrorCode::AlreadyExists);
    CHECK_ERR(db->createCollection(""), ErrorCode::InvalidArgument);
    CHECK_ERR(db->createCollection("bad\nname"), ErrorCode::InvalidArgument);
    CHECK_ERR(db->createCollection(std::string("\xff\xfe", 2)), ErrorCode::InvalidArgument);
    auto a = db->openCollection("a");
    REQUIRE_OK(a);
    REQUIRE_OK(a->put("x", "1"));
    {
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        REQUIRE_OK(db->renameCollection(*tx, "a", "a2"));
        REQUIRE_OK(db->dropCollection(*tx, "b"));
        REQUIRE_OK(db->createCollection(*tx, "b")); // 같은 이름을 다시
        auto list = db->listCollections(*tx);
        REQUIRE_OK(list);
        REQUIRE(list->size() == 2);
        CHECK((*list)[0].name == "a2");
        tx->rollback();
    }
    auto list = db->listCollections();
    REQUIRE_OK(list);
    REQUIRE(list->size() == 2);
    CHECK((*list)[0].name == "a");
    REQUIRE_OK(db->renameCollection("a", "renamed"));
    CHECK(*a->get("x") == "1"); // 핸들은 ID 로 가리킨다
    auto info = a->info();
    REQUIRE_OK(info);
    CHECK(info->name == "renamed");
    REQUIRE_OK(db->dropCollection("renamed"));
    CHECK_ERR(a->get("x"), ErrorCode::NotFound);
    CHECK_ERR(db->openCollection("renamed"), ErrorCode::NotFound);
    REQUIRE_OK(db->close());
    auto db2 = Database::open(path);
    REQUIRE_OK(db2);
    list = db2->listCollections();
    REQUIRE_OK(list);
    REQUIRE(list->size() == 1);
    CHECK((*list)[0].name == "b");
    auto rep = db2->verify();
    REQUIRE_OK(rep);
    CHECK(rep->ok);
    CHECK(rep->unreferencedPages == 0);
}

TEST_CASE("scan: prefix, range, reverse, limit, paging, filter, keysOnly") {
    auto db = Database::openInMemory();
    REQUIRE_OK(db);
    auto c = db->createCollection("c");
    REQUIRE_OK(c);
    auto tx = db->beginWrite();
    REQUIRE_OK(tx);
    for (int i = 0; i < 1000; ++i) {
        REQUIRE_OK(c->put(*tx, keyFor(i), valueFor(i)));
    }
    REQUIRE_OK(c->put(*tx, "user_a", "A"));
    REQUIRE_OK(c->put(*tx, "user_b", "B"));
    REQUIRE_OK(c->put(*tx, "user_", "root"));
    REQUIRE_OK(c->put(*tx, "users", "not-prefix-match"));
    REQUIRE_OK(tx->commit());

    auto p = c->scanPrefix("user_");
    REQUIRE_OK(p);
    REQUIRE(p->size() == 3);
    CHECK((*p)[0].key == "user_");
    CHECK((*p)[2].value == "B");

    auto r = c->scanRange(keyFor(10), keyFor(20));
    REQUIRE_OK(r);
    REQUIRE(r->size() == 10);
    CHECK(r->front().key == keyFor(10));
    CHECK(r->back().key == keyFor(19));

    ScanOptions o;
    o.prefix = "key";
    o.reverse = true;
    o.limit = 5;
    auto rev = c->scan(o);
    REQUIRE_OK(rev);
    REQUIRE(rev->size() == 5);
    CHECK(rev->front().key == keyFor(999));
    // 페이지 처리
    std::vector<std::string> all;
    ScanOptions page;
    page.prefix = "key";
    page.limit = 77;
    for (;;) {
        auto batch = c->scan(page);
        REQUIRE_OK(batch);
        if (batch->empty()) {
            break;
        }
        for (auto& rec : *batch) {
            all.push_back(rec.key);
        }
        page.startAfter = batch->back().key;
    }
    REQUIRE(all.size() == 1000);
    CHECK(std::is_sorted(all.begin(), all.end()));
    // 필터 · 키만
    ScanOptions f;
    f.prefix = "key";
    f.filter = [](std::string_view k, std::string_view) { return k.ends_with("7"); };
    f.keysOnly = true;
    auto fr = c->scan(f);
    REQUIRE_OK(fr);
    CHECK(fr->size() == 100);
    CHECK(fr->front().value.empty());
    // 포함 경계
    ScanOptions inc;
    inc.lowerBound = keyFor(5);
    inc.lowerInclusive = false;
    inc.upperBound = keyFor(8);
    inc.upperInclusive = true;
    auto ir = c->scan(inc);
    REQUIRE_OK(ir);
    REQUIRE(ir->size() == 3);
    CHECK(ir->front().key == keyFor(6));
    // 빈 범위
    auto er = c->scanRange(keyFor(9), keyFor(1));
    REQUIRE_OK(er);
    CHECK(er->empty());
    // 결과 한도
    DatabaseOptions lim;
    lim.limits.maxScanResults = 10;
    auto db2 = Database::openInMemory(lim);
    REQUIRE_OK(db2);
    auto c2 = db2->createCollection("c");
    REQUIRE_OK(c2);
    for (int i = 0; i < 20; ++i) {
        REQUIRE_OK(c2->put(keyFor(i), "v"));
    }
    CHECK_ERR(c2->scan(), ErrorCode::LimitExceeded);
    auto ok = c2->scanPrefix("key", 10);
    REQUIRE_OK(ok);
    CHECK(ok->size() == 10);
}

TEST_CASE("cursor navigation and invalidation") {
    auto db = Database::openInMemory();
    REQUIRE_OK(db);
    auto c = db->createCollection("c");
    REQUIRE_OK(c);
    for (int i = 0; i < 300; ++i) {
        REQUIRE_OK(c->put(keyFor(i * 2), valueFor(i)));
    }
    {
        auto rt = db->beginRead();
        REQUIRE_OK(rt);
        auto cur = c->cursor(*rt);
        REQUIRE_OK(cur);
        REQUIRE_OK(cur->seekFirst());
        int n = 0;
        std::string prev;
        while (cur->valid()) {
            CHECK(std::string(cur->key()) > prev);
            prev = cur->key();
            auto v = cur->value();
            REQUIRE_OK(v);
            ++n;
            REQUIRE_OK(cur->next());
        }
        CHECK(n == 300);
        REQUIRE_OK(cur->seek(keyFor(11)));
        REQUIRE(cur->valid());
        CHECK(cur->key() == keyFor(12));
        REQUIRE_OK(cur->seekForPrev(keyFor(11)));
        CHECK(cur->key() == keyFor(10));
        REQUIRE_OK(cur->prev());
        CHECK(cur->key() == keyFor(8));
        REQUIRE_OK(cur->seekLast());
        CHECK(cur->key() == keyFor(598));
        rt->end();
        CHECK_FALSE(cur->valid());
        CHECK_ERR(cur->next(), ErrorCode::InvalidState);
    }
    {
        // 쓰기 트랜잭션 안에서 바꾸며 순회
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        auto cur = c->cursor(*tx);
        REQUIRE_OK(cur);
        REQUIRE_OK(cur->seekFirst());
        int seen = 0;
        while (cur->valid()) {
            const std::string k(cur->key());
            ++seen;
            auto e = c->erase(*tx, k); // 지우면서 지나간다
            REQUIRE_OK(e);
            REQUIRE_OK(cur->next());
        }
        CHECK(seen == 300);
        CHECK(*c->count(*tx) == 0);
        tx->rollback();
    }
    CHECK(*c->count() == 300);
}

TEST_CASE("large values use overflow pages and survive reopen") {
    TempDir dir;
    const auto path = dir / "big.daty";
    const std::string big = valueFor(1, 5 * 1024 * 1024 + 17);
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        auto c = db->openOrCreateCollection("blobs");
        REQUIRE_OK(c);
        REQUIRE_OK(c->put("big", big));
        REQUIRE_OK(c->put("empty", ""));
        REQUIRE_OK(c->put("big", big + "x")); // 교체 — 이전 사슬은 해제
        REQUIRE_OK(c->put("big", big));
    }
    auto db = Database::open(path);
    REQUIRE_OK(db);
    auto c = db->openCollection("blobs");
    REQUIRE_OK(c);
    CHECK(*c->get("big") == big);
    CHECK(c->get("empty")->empty());
    std::string out;
    auto got = c->getInto("big", out);
    REQUIRE_OK(got);
    CHECK(*got);
    CHECK(out.size() == big.size());
    auto rep = db->verify();
    REQUIRE_OK(rep);
    CHECK(rep->ok);
    CHECK(rep->unreferencedPages == 0);
    // 값 크기 한도
    DatabaseOptions o;
    o.limits.maxValueSize = 1024;
    auto db2 = Database::openInMemory(o);
    REQUIRE_OK(db2);
    auto c2 = db2->createCollection("c");
    REQUIRE_OK(c2);
    CHECK_ERR(c2->put("k", std::string(1025, 'v')), ErrorCode::LimitExceeded);
}

TEST_CASE("value compression") {
    if (!isCompressionSupported(ValueCompression::Zstd)) {
        auto db = Database::openInMemory();
        REQUIRE_OK(db);
        CHECK_ERR(db->createCollection("z", CollectionOptions{.compression = ValueCompression::Zstd}),
                  ErrorCode::UnsupportedFeature);
        return;
    }
    TempDir dir;
    const auto path = dir / "z.daty";
    const std::string compressible(200000, 'A');
    const std::string random = valueFor(3, 4000);
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        auto z = db->createCollection("z", CollectionOptions{.compression = ValueCompression::Zstd});
        REQUIRE_OK(z);
        auto l = db->createCollection("l", CollectionOptions{.compression = ValueCompression::Lz4});
        REQUIRE_OK(l);
        REQUIRE_OK(z->put("c", compressible));
        REQUIRE_OK(z->put("r", random));
        REQUIRE_OK(z->put("s", "short"));
        REQUIRE_OK(l->put("c", compressible));
        auto info = db->info();
        REQUIRE_OK(info);
        CHECK((info->requiredFeatures & 1) == 1);
        // 압축이 실제로 공간을 줄였다
        CHECK(info->pageCount < 20);
    }
    auto db = Database::open(path);
    REQUIRE_OK(db);
    CHECK(*db->openCollection("z")->get("c") == compressible);
    CHECK(*db->openCollection("z")->get("r") == random);
    CHECK(*db->openCollection("l")->get("c") == compressible);
    auto rep = db->verify();
    REQUIRE_OK(rep);
    CHECK(rep->ok);
}

TEST_CASE("read-only open and multi-open policy") {
    TempDir dir;
    const auto path = dir / "ro.daty";
    {
        auto db = Database::open(path);
        REQUIRE_OK(db);
        REQUIRE_OK(db->openOrCreateCollection("c")->put("k", "v"));
    }
    {
        auto rw = Database::open(path);
        REQUIRE_OK(rw);
        // 같은 파일을 다시 읽기 · 쓰기로 열 수 없다
        DatabaseOptions o;
        o.lockTimeout = std::chrono::milliseconds(50);
        CHECK_ERR(Database::open(path, o), ErrorCode::Busy);
        o.readOnly = true;
        CHECK_ERR(Database::open(path, o), ErrorCode::Busy);
    }
    DatabaseOptions ro;
    ro.readOnly = true;
    ro.mode = OpenMode::OpenExisting;
    auto a = Database::open(path, ro);
    REQUIRE_OK(a);
    auto b = Database::open(path, ro); // 읽기 전용은 함께 열 수 있다
    REQUIRE_OK(b);
    CHECK(a->isReadOnly());
    CHECK(*a->openCollection("c")->get("k") == "v");
    CHECK_ERR(a->beginWrite(), ErrorCode::ReadOnly);
    CHECK_ERR(a->openCollection("c")->put("k", "x"), ErrorCode::ReadOnly);
    CHECK_ERR(a->createCollection("new"), ErrorCode::ReadOnly);
    DatabaseOptions w;
    w.lockTimeout = std::chrono::milliseconds(50);
    CHECK_ERR(Database::open(path, w), ErrorCode::Busy);
    // 없는 파일을 읽기 전용으로 만들지 않는다
    CHECK_ERR(Database::open(dir / "none.daty", DatabaseOptions{.readOnly = true}), ErrorCode::NotFound);
}

TEST_CASE("readers see a stable snapshot; commit waits for readers") {
    TempDir dir;
    DatabaseOptions o;
    o.lockTimeout = std::chrono::milliseconds(100);
    auto db = Database::open(dir / "iso.daty", o);
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c");
    REQUIRE_OK(c);
    REQUIRE_OK(c->put("k", "1"));
    auto rt = db->beginRead();
    REQUIRE_OK(rt);
    auto tx = db->beginWrite();
    REQUIRE_OK(tx);
    REQUIRE_OK(c->put(*tx, "k", "2"));
    CHECK(*c->get(*rt, "k") == "1");
    CHECK_ERR(tx->commit(), ErrorCode::Busy); // 읽기가 끝나지 않았다
    CHECK(tx->isActive());                    // 다시 commit 할 수 있다
    CHECK(*c->get(*rt, "k") == "1");
    rt->end();
    REQUIRE_OK(tx->commit());
    CHECK(*c->get("k") == "2");
    // 쓰기는 하나만
    auto w1 = db->beginWrite();
    REQUIRE_OK(w1);
    CHECK_ERR(db->beginWrite(TransactionOptions{std::chrono::milliseconds(20)}), ErrorCode::Busy);
}

TEST_CASE("concurrent readers and a writer") {
    TempDir dir;
    auto db = Database::open(dir / "conc.daty");
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c");
    REQUIRE_OK(c);
    REQUIRE_OK(c->put("counter", "0"));
    std::atomic<bool> stop{false};
    std::atomic<int> readErrors{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back([&] {
            while (!stop) {
                auto rt = db->beginRead();
                if (!rt) {
                    continue;
                }
                auto a = c->get(*rt, "counter");
                auto b = c->get(*rt, "counter");
                auto s = c->scanPrefix(*rt, "item", 0);
                if (!a || !b || *a != *b || !s || s->size() != std::stoull(*a)) {
                    ++readErrors;
                }
            }
        });
    }
    for (int i = 1; i <= 200; ++i) {
        auto tx = db->beginWrite();
        REQUIRE_OK(tx);
        REQUIRE_OK(c->put(*tx, "item" + keyFor(i), "x"));
        REQUIRE_OK(c->put(*tx, "counter", std::to_string(i)));
        Status s = tx->commit();
        while (!s && s.error().code == ErrorCode::Busy) {
            s = tx->commit();
        }
        REQUIRE_OK(s);
    }
    stop = true;
    for (auto& t : readers) {
        t.join();
    }
    CHECK(readErrors == 0);
    CHECK(*c->get("counter") == "200");
}

TEST_CASE("durability modes, checkpoint, sync, statistics") {
    TempDir dir;
    const auto path = dir / "d.daty";
    {
        DatabaseOptions o;
        o.durability = Durability::NoSync;
        o.walCheckpointSize = 64 * 1024; // 자동 체크포인트가 자주 일어난다
        o.cacheSize = 64 * 4096;         // 작은 캐시 — 교체 경로
        auto db = Database::open(path, o);
        REQUIRE_OK(db);
        auto c = db->openOrCreateCollection("c");
        REQUIRE_OK(c);
        for (int t = 0; t < 50; ++t) {
            auto tx = db->beginWrite();
            REQUIRE_OK(tx);
            for (int i = 0; i < 100; ++i) {
                REQUIRE_OK(c->put(*tx, keyFor(t * 100 + i), valueFor(t * 100 + i, 100)));
            }
            REQUIRE_OK(tx->commit());
        }
        REQUIRE_OK(db->sync());
        REQUIRE_OK(db->checkpoint());
        auto st = db->statistics();
        REQUIRE_OK(st);
        CHECK(st->commits >= 50);
        CHECK(st->checkpoints >= 1);
        CHECK(st->info.walSize <= 64);
        REQUIRE(st->collections.size() == 1);
        CHECK(st->collections[0].recordCount == 5000);
        CHECK(st->cache.capacityPages == 64);
    }
    auto db = Database::open(path);
    REQUIRE_OK(db);
    CHECK(*db->openCollection("c")->count() == 5000);
    auto rep = db->verify();
    REQUIRE_OK(rep);
    CHECK(rep->ok);
}

TEST_CASE("objects after close report InvalidState") {
    TempDir dir;
    auto db = Database::open(dir / "close.daty");
    REQUIRE_OK(db);
    auto c = db->openOrCreateCollection("c");
    REQUIRE_OK(c);
    auto rt = db->beginRead();
    REQUIRE_OK(rt);
    rt->end();
    REQUIRE_OK(db->close());
    CHECK_FALSE(db->isOpen());
    CHECK_ERR(c->get("k"), ErrorCode::InvalidState);
    CHECK_ERR(db->beginWrite(), ErrorCode::InvalidState);
    REQUIRE_OK(db->close()); // 두 번 닫아도 된다
}

TEST_CASE("integer key encodings sort numerically") {
    auto db = Database::openInMemory();
    REQUIRE_OK(db);
    auto c = db->createCollection("n");
    REQUIRE_OK(c);
    std::vector<i64> nums{-1000000, -5, -1, 0, 1, 7, 255, 256, 1 << 20, INT64_MAX, INT64_MIN};
    for (i64 n : nums) {
        REQUIRE_OK(c->put(encodeI64Key(n), std::to_string(n)));
    }
    std::sort(nums.begin(), nums.end());
    auto all = c->scan();
    REQUIRE_OK(all);
    REQUIRE(all->size() == nums.size());
    for (usize i = 0; i < nums.size(); ++i) {
        CHECK(*decodeI64Key((*all)[i].key) == nums[i]);
    }
    CHECK_FALSE(encodeF64Key(std::nan("")));
    CHECK(*encodeF64Key(-0.0) == *encodeF64Key(0.0));
    CHECK(compareKeys(*encodeF64Key(-1.5), *encodeF64Key(2.25)) < 0);
    CHECK(compareKeys(*encodeF64Key(-INFINITY), *encodeF64Key(-1e308)) < 0);
}
