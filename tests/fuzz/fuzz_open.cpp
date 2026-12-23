// libFuzzer 대상 (Clang, DATORYTA_BUILD_FUZZERS=ON): 임의 바이트를 데이터베이스 파일 (와 WAL) 로 보고 연다.
//   입력: [u32 dbLength (LE)] [db bytes] [wal bytes] — 길이가 모자라면 전체를 데이터베이스 파일로 쓴다.
// 열기 · 복구 · 검증 · 전체 순회가 충돌 없이 끝나야 한다 (오류 반환은 정상).
// 결정론적 변형 시험은 tests/fuzz/test_fuzz_smoke.cpp (항상 실행).

#include <cstddef>
#include <cstdint>
#include <cstring>

#include <datoryta/Datoryta.hpp>

using namespace datoryta;

namespace {

bool writeFile(StorageBackend& backend, const char* name, const std::uint8_t* data, std::size_t size) {
    auto f = backend.openFile(name, FileOpenOptions{FileOpenMode::CreateNew, true});
    if (!f) {
        return false;
    }
    return (*f)->writeAt(0, ConstByteSpan(reinterpret_cast<const std::byte*>(data), size)).has_value();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    auto backend = createMemoryStorage();
    std::size_t dbLen = size;
    const std::uint8_t* db = data;
    const std::uint8_t* wal = nullptr;
    std::size_t walLen = 0;
    if (size >= 4) {
        std::uint32_t declared = 0;
        std::memcpy(&declared, data, 4); // 시험 입력 — 엔디언은 상관없다
        if (declared <= size - 4) {
            db = data + 4;
            dbLen = declared;
            wal = db + dbLen;
            walLen = size - 4 - dbLen;
        }
    }
    if (!writeFile(*backend, "fuzz.daty", db, dbLen)) {
        return 0;
    }
    if (wal && walLen > 0 && !writeFile(*backend, "fuzz.daty-wal", wal, walLen)) {
        return 0;
    }
    DatabaseOptions o;
    o.mode = OpenMode::OpenExisting;
    o.backend = backend;
    o.cacheSize = 64 * 65536;
    o.limits.maxDatabaseSize = 64 * kMiB; // 퍼저 메모리 보호
    o.limits.maxValueSize = 16 * kMiB;
    o.limits.maxCompressionOutputSize = 16 * kMiB;
    o.limits.maxWalSize = 64 * kMiB;
    o.limits.maxScanResults = 100000;
    for (bool readOnly : {true, false}) {
        o.readOnly = readOnly;
        auto opened = Database::open("fuzz.daty", o);
        if (!opened) {
            continue;
        }
        (void)opened->verify();
        if (auto list = opened->listCollections()) {
            for (const auto& info : *list) {
                if (auto c = opened->openCollection(info.name)) {
                    ScanOptions so;
                    so.limit = 100000;
                    (void)c->scan(so);
                }
            }
        }
        (void)opened->close();
    }
    return 0;
}
