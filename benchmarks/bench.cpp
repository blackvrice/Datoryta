// Datoryta 벤치마크 — 실제로 측정한 값만 출력한다. docs/Performance.md
//
//   datoryta_bench [--dir <work>] [--records <n>] [--value-size <bytes>] [--durability full|nosync]
//                  [--compression none|zstd] [--data random|compressible] [--quick]
// 기본: 여러 시나리오를 차례로 실행하고 Markdown 표 한 줄씩 출력한다.
// 측정 조건 (출력에 함께 적는다): 페이지 4 KiB, 캐시 32 MiB, 쓰기 트랜잭션 크기, 동기화 정책.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <datoryta/Datoryta.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

using namespace datoryta;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

double seconds(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double>(b - a).count(); }

u64 peakMemoryBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) {
        return pmc.PeakWorkingSetSize;
    }
    return 0;
#else
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
#if defined(__APPLE__)
    return static_cast<u64>(ru.ru_maxrss);
#else
    return static_cast<u64>(ru.ru_maxrss) * 1024;
#endif
#endif
}

struct Config {
    fs::path dir;
    u64 records = 100000;
    usize valueSize = 32;
    Durability durability = Durability::Full;
    ValueCompression compression = ValueCompression::None;
    bool compressible = false;
    u64 txSize = 1000; // 레코드 / 쓰기 트랜잭션
};

std::string key(u64 i) {
    char b[24];
    std::snprintf(b, sizeof b, "k%015llu", static_cast<unsigned long long>(i));
    return b;
}

std::string makeValue(u64 i, const Config& c) {
    std::string v(c.valueSize, '\0');
    if (c.compressible) {
        for (usize k = 0; k < v.size(); ++k) {
            v[k] = static_cast<char>('a' + (k / 64 + i) % 4);
        }
    } else {
        std::mt19937_64 g(i * 0x9E3779B97F4A7C15ull + 1);
        for (usize k = 0; k < v.size(); k += 8) {
            const u64 r = g();
            std::memcpy(v.data() + k, &r, std::min<usize>(8, v.size() - k));
        }
    }
    return v;
}

struct Row {
    std::string scenario;
    std::string op;
    u64 ops = 0;
    double secs = 0;
    std::string note;
};

std::vector<Row> g_rows;

void report(const Config& c, std::string op, u64 ops, double secs, std::string note = {}) {
    char scen[160];
    std::snprintf(scen, sizeof scen, "%llu x %zuB %s %s %s", static_cast<unsigned long long>(c.records), c.valueSize,
                  c.compressible ? "compressible" : "random", std::string(durabilityName(c.durability)).c_str(),
                  std::string(valueCompressionName(c.compression)).c_str());
    const double rate = secs > 0 ? static_cast<double>(ops) / secs : 0;
    std::printf("| %s | %s | %llu | %.3f | %.0f | %s |\n", scen, op.c_str(), static_cast<unsigned long long>(ops), secs,
                rate, note.c_str());
    std::fflush(stdout);
    g_rows.push_back(Row{scen, op, ops, secs, note});
}

bool check(const Status& s, const char* what) {
    if (!s) {
        std::fprintf(stderr, "%s: %s\n", what, s.error().describe().c_str());
        return false;
    }
    return true;
}

int runScenario(const Config& c, bool full) {
    const fs::path path = c.dir / "bench.daty";
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(fs::path(path).concat("-wal"), ec);
    fs::remove(fs::path(path).concat(".backup"), ec);
    DatabaseOptions o;
    o.durability = c.durability;
    auto db = Database::open(path, o);
    if (!db) {
        std::fprintf(stderr, "open: %s\n", db.error().describe().c_str());
        return 1;
    }
    auto coll = db->openOrCreateCollection("bench", CollectionOptions{.compression = c.compression});
    if (!coll) {
        return 1;
    }
    std::vector<u64> order(c.records);
    for (u64 i = 0; i < c.records; ++i) {
        order[i] = i;
    }
    std::mt19937_64 g(42);
    std::vector<u64> shuffled = order;
    std::shuffle(shuffled.begin(), shuffled.end(), g);

    auto insertAll = [&](const std::vector<u64>& ids, const char* label) -> bool {
        const auto t0 = Clock::now();
        for (u64 start = 0; start < ids.size(); start += c.txSize) {
            auto tx = db->beginWrite();
            if (!tx) {
                return false;
            }
            const u64 end = std::min<u64>(ids.size(), start + c.txSize);
            for (u64 i = start; i < end; ++i) {
                if (!check(coll->put(*tx, key(ids[i]), makeValue(ids[i], c)), "put")) {
                    return false;
                }
            }
            if (!check(tx->commit(), "commit")) {
                return false;
            }
        }
        report(c, label, ids.size(), seconds(t0, Clock::now()), std::to_string(c.txSize) + " records/tx");
        return true;
    };

    // 순차 삽입 (첫 실행) — 같은 파일에 무작위 삽입은 새 데이터베이스로
    if (!insertAll(order, "sequential insert")) {
        return 1;
    }
    {
        // 순차 읽기 (스캔과 구분: 키마다 get)
        auto t0 = Clock::now();
        std::string out;
        auto rt = db->beginRead();
        for (u64 i = 0; i < c.records; ++i) {
            auto r = coll->getInto(*rt, key(i), out);
            if (!r || !*r) {
                std::fprintf(stderr, "read failed\n");
                return 1;
            }
        }
        report(c, "sequential read (get)", c.records, seconds(t0, Clock::now()), "one read transaction");
        t0 = Clock::now();
        for (u64 i : shuffled) {
            auto r = coll->getInto(*rt, key(i), out);
            if (!r || !*r) {
                return 1;
            }
        }
        report(c, "random read (get)", c.records, seconds(t0, Clock::now()), "one read transaction");
        t0 = Clock::now();
        ScanOptions so;
        so.limit = c.records;
        auto all = coll->scan(*rt, so);
        if (!all || all->size() != c.records) {
            return 1;
        }
        report(c, "range scan (all)", c.records, seconds(t0, Clock::now()));
        t0 = Clock::now();
        u64 prefixHits = 0;
        for (int p = 0; p < 100; ++p) {
            auto r = coll->scanPrefix(*rt, "k" + std::string(14 - std::to_string(c.records / 10).size(), '0') +
                                                std::to_string(p),
                                      0);
            if (!r) {
                return 1;
            }
            prefixHits += r->size();
        }
        report(c, "prefix scan (100 prefixes)", prefixHits, seconds(t0, Clock::now()), "records returned");
    }
    if (full) {
        // 동시 읽기: 4 스레드 무작위 get
        const int threads = 4;
        std::atomic<u64> done{0};
        const u64 perThread = std::min<u64>(c.records, 200000);
        const auto t0 = Clock::now();
        std::vector<std::thread> ts;
        for (int t = 0; t < threads; ++t) {
            ts.emplace_back([&, t] {
                std::mt19937_64 tg(t + 7);
                std::string out;
                auto rt = db->beginRead();
                for (u64 i = 0; i < perThread; ++i) {
                    if (coll->getInto(*rt, key(tg() % c.records), out)) {
                        ++done;
                    }
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        report(c, "concurrent random read (4 threads)", done.load(), seconds(t0, Clock::now()));
    }
    {
        // 갱신 (무작위 순서)
        std::vector<u64> part(shuffled.begin(), shuffled.begin() + static_cast<std::ptrdiff_t>(std::min<u64>(c.records, 100000)));
        if (!insertAll(part, "update (random keys)")) {
            return 1;
        }
    }
    {
        // 트랜잭션 커밋 (레코드 하나짜리 트랜잭션)
        const u64 n = c.durability == Durability::Full ? 500 : 5000;
        const auto t0 = Clock::now();
        for (u64 i = 0; i < n; ++i) {
            if (!check(coll->put(key(i % c.records), makeValue(i + 7, c)), "single put")) {
                return 1;
            }
        }
        report(c, "single-record commit", n, seconds(t0, Clock::now()), "1 record/tx");
    }
    {
        auto t0 = Clock::now();
        if (!check(db->checkpoint(), "checkpoint")) {
            return 1;
        }
        report(c, "checkpoint", 1, seconds(t0, Clock::now()));
        t0 = Clock::now();
        BackupOptions bo;
        bo.overwrite = true;
        bo.verify = false;
        auto b = DatabaseBackup::create(*db, fs::path(path).concat(".backup"), bo);
        if (!b) {
            std::fprintf(stderr, "backup: %s\n", b.error().describe().c_str());
            return 1;
        }
        report(c, "backup (snapshot copy)", b->pageCount, seconds(t0, Clock::now()), "pages");
    }
    {
        // 삭제 (무작위 절반)
        const u64 half = c.records / 2;
        const auto t0 = Clock::now();
        for (u64 start = 0; start < half; start += c.txSize) {
            auto tx = db->beginWrite();
            if (!tx) {
                std::fprintf(stderr, "beginWrite: %s\n", tx.error().describe().c_str());
                return 1;
            }
            for (u64 i = start; i < std::min(half, start + c.txSize); ++i) {
                auto r = coll->erase(*tx, key(shuffled[i]));
                if (!r) {
                    std::fprintf(stderr, "erase: %s\n", r.error().describe().c_str());
                    return 1;
                }
            }
            if (!check(tx->commit(), "commit")) {
                return 1;
            }
        }
        report(c, "delete (random keys)", half, seconds(t0, Clock::now()), std::to_string(c.txSize) + " records/tx");
    }
    // 통계를 먼저 읽는다 (아래 검증이 캐시 적중률을 바꾼다)
    auto stats = db->statistics(false);
    auto info = db->info();
    {
        // 정확성: 삭제까지 끝난 뒤 전체 무결성 검사와 레코드 수
        const auto t0 = Clock::now();
        auto rep = db->verify();
        auto n = coll->count();
        if (!rep || !rep->ok || !n || *n != c.records - c.records / 2) {
            std::fprintf(stderr, "verification failed after delete\n");
            return 1;
        }
        report(c, "integrity check (verify)", rep->recordsChecked, seconds(t0, Clock::now()), "ok, record count matches");
    }
    if (stats && info) {
        char note[200];
        std::snprintf(note, sizeof note, "file %.1f MiB, free pages %llu, cache hit rate %.3f",
                      static_cast<double>(info->fileSize) / (1024.0 * 1024.0),
                      static_cast<unsigned long long>(info->freePageCount), stats->cache.hitRate());
        report(c, "final state", 0, 0, note);
    }
    // 복구: WAL 에 커밋을 남기고 닫은 뒤 다시 연다
    if (full) {
        if (!check(db->close(), "close")) {
            return 1;
        }
        DatabaseOptions keep = o;
        keep.checkpointOnClose = false;
        keep.walCheckpointSize = 0;
        {
            auto d2 = Database::open(path, keep);
            if (!d2) {
                return 1;
            }
            auto c2 = d2->openCollection("bench");
            for (u64 start = 0; start < std::min<u64>(c.records, 20000); start += c.txSize) {
                auto tx = d2->beginWrite();
                for (u64 i = start; i < start + c.txSize && i < c.records; ++i) {
                    (void)c2->put(*tx, key(i), makeValue(i + 3, c));
                }
                (void)tx->commit();
            }
        }
        const auto walBytes = fs::file_size(fs::path(path).concat("-wal"));
        const auto t0 = Clock::now();
        auto d3 = Database::open(path, o);
        if (!d3) {
            return 1;
        }
        const double s = seconds(t0, Clock::now());
        const auto rep = d3->recoveryReport();
        char note[120];
        std::snprintf(note, sizeof note, "WAL %.1f MiB, %llu pages", static_cast<double>(walBytes) / (1024.0 * 1024.0),
                      static_cast<unsigned long long>(rep.pagesApplied));
        report(c, "recovery (open with WAL)", rep.transactionsApplied, s, note);
    }
    return 0;
}

int runRandomInsert(const Config& c) {
    const fs::path path = c.dir / "bench-random.daty";
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(fs::path(path).concat("-wal"), ec);
    DatabaseOptions o;
    o.durability = c.durability;
    auto db = Database::open(path, o);
    if (!db) {
        return 1;
    }
    auto coll = db->openOrCreateCollection("bench", CollectionOptions{.compression = c.compression});
    std::vector<u64> ids(c.records);
    for (u64 i = 0; i < c.records; ++i) {
        ids[i] = i;
    }
    std::mt19937_64 g(43);
    std::shuffle(ids.begin(), ids.end(), g);
    auto t0 = Clock::now();
    for (u64 start = 0; start < ids.size(); start += c.txSize) {
        auto tx = db->beginWrite();
        for (u64 i = start; i < std::min<u64>(ids.size(), start + c.txSize); ++i) {
            if (!check(coll->put(*tx, key(ids[i]), makeValue(ids[i], c)), "put")) {
                return 1;
            }
        }
        if (!check(tx->commit(), "commit")) {
            return 1;
        }
    }
    report(c, "random insert", c.records, seconds(t0, Clock::now()), std::to_string(c.txSize) + " records/tx");
    // 배치 삽입: putBatch 하나 + 커밋 하나 (새 컬렉션)
    const u64 batchN = std::min<u64>(c.records, 100000);
    std::vector<std::string> ks, vs;
    ks.reserve(batchN);
    vs.reserve(batchN);
    for (u64 i = 0; i < batchN; ++i) {
        ks.push_back(key(i));
        vs.push_back(makeValue(i, c));
    }
    std::vector<KeyValue> items;
    items.reserve(batchN);
    for (u64 i = 0; i < batchN; ++i) {
        items.push_back(KeyValue{ks[i], vs[i]});
    }
    auto b = db->openOrCreateCollection("batch", CollectionOptions{.compression = c.compression});
    t0 = Clock::now();
    auto tx = db->beginWrite();
    if (!check(b->putBatch(*tx, items), "putBatch") || !check(tx->commit(), "commit")) {
        return 1;
    }
    report(c, "batch insert (1 transaction)", batchN, seconds(t0, Clock::now()), "putBatch");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    Config base;
    base.dir = fs::temp_directory_path() / "datoryta-bench";
    bool quick = false;
    std::optional<u64> onlyRecords;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--dir" && i + 1 < argc) {
            base.dir = argv[++i];
        } else if (a == "--quick") {
            quick = true;
        } else if (a == "--records" && i + 1 < argc) {
            onlyRecords = std::stoull(argv[++i]);
        } else {
            std::fprintf(stderr, "usage: datoryta_bench [--dir <work>] [--quick] [--records <n>]\n");
            return 2;
        }
    }
    fs::create_directories(base.dir);
    const auto vi = versionInfo();
    std::printf("Datoryta %s benchmark — page 4096 B, cache 32 MiB, work dir %s\n\n", std::string(vi.string).c_str(),
                base.dir.string().c_str());
    std::printf("| scenario | operation | ops | seconds | ops/s | note |\n|---|---|---|---|---|---|\n");

    std::vector<Config> suite;
    auto add = [&](u64 n, usize vsize, Durability d, ValueCompression comp, bool compressible) {
        Config c = base;
        c.records = onlyRecords ? *onlyRecords : n;
        c.valueSize = vsize;
        c.durability = d;
        c.compression = comp;
        c.compressible = compressible;
        suite.push_back(c);
    };
    if (quick) {
        add(10000, 32, Durability::Full, ValueCompression::None, false);
    } else {
        // 소형 Key-Value: 10k · 100k · 1M (Full), 1M NoSync
        add(10000, 32, Durability::Full, ValueCompression::None, false);
        add(100000, 32, Durability::Full, ValueCompression::None, false);
        add(1000000, 32, Durability::Full, ValueCompression::None, false);
        add(1000000, 32, Durability::NoSync, ValueCompression::None, false);
        // 1 KiB · 4 KiB 레코드
        add(100000, 1024, Durability::Full, ValueCompression::None, false);
        add(50000, 4096, Durability::Full, ValueCompression::None, false);
        // 대용량 바이너리 (Overflow)
        add(1000, 256 * 1024, Durability::Full, ValueCompression::None, false);
        // 압축: 압축 가능 · 어려운 데이터 (Zstd)
        if (isCompressionSupported(ValueCompression::Zstd)) {
            add(100000, 1024, Durability::Full, ValueCompression::Zstd, true);
            add(100000, 1024, Durability::Full, ValueCompression::Zstd, false);
            add(100000, 1024, Durability::Full, ValueCompression::None, true);
        }
    }
    for (const auto& c : suite) {
        if (runScenario(c, true) != 0 || runRandomInsert(c) != 0) {
            std::fprintf(stderr, "scenario failed\n");
            return 1;
        }
    }
    std::printf("\npeak process memory (working set / max RSS): %.1f MiB\n",
                static_cast<double>(peakMemoryBytes()) / (1024.0 * 1024.0));
    std::error_code ec;
    fs::remove_all(base.dir, ec);
    return 0;
}
