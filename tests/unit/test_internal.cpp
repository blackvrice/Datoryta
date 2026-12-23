// 내부 구성 요소 단위 시험 (정적 라이브러리 빌드에서만 — 내부 심볼)

#include "support/TestSupport.hpp"

#include "btree/BTree.hpp"
#include "core/Internal.hpp"
#include "page/PageFormat.hpp"
#include "record/ValueCodec.hpp"
#include "wal/Wal.hpp"

using namespace datoryta;
using namespace datoryta::detail;
using namespace daty_test;

TEST_CASE("file header round trip and validation") {
    FileHeader h;
    h.pageSize = 8192;
    h.databaseId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    h.pageCount = 10;
    h.catalogRoot = 1;
    h.nextCollectionId = 3;
    h.lastCommittedTx = 77;
    h.walGeneration = 5;
    h.checkpointLsn = 99;
    h.collectionCount = 2;
    PageBuf page(8192);
    writeFileHeader(h, page);
    CHECK(hasFileMagic(page));
    auto p = parseFileHeader(page);
    REQUIRE_OK(p);
    CHECK(p->pageSize == 8192);
    CHECK(p->databaseId == h.databaseId);
    CHECK(p->lastCommittedTx == 77);
    CHECK(p->walGeneration == 5);
    // 리틀 엔디언 고정 위치 (docs/FileFormat.md)
    CHECK(loadU32(page.data() + 12) == 256);  // headerSize
    CHECK(loadU32(page.data() + 16) == 8192); // pageSize

    // 체크섬
    auto bad = page;
    bad[100] ^= std::byte{1};
    CHECK_ERR(parseFileHeader(bad), ErrorCode::ChecksumMismatch);
    // 모르는 필수 기능
    FileHeader f = h;
    f.requiredFeatures = u64{1} << 40;
    writeFileHeader(f, page);
    CHECK_ERR(parseFileHeader(page), ErrorCode::UnsupportedFeature);
    // 더 새로운 최소 리더 버전
    FileHeader v = h;
    v.minReaderVersion = 9;
    writeFileHeader(v, page);
    CHECK_ERR(parseFileHeader(page), ErrorCode::UnsupportedFormat);
    // 잘못된 페이지 크기 · 페이지 수
    FileHeader s = h;
    s.pageSize = 5000;
    writeFileHeader(s, page);
    CHECK_FALSE(parseFileHeader(page));
    FileHeader c = h;
    c.pageCount = 1;
    writeFileHeader(c, page);
    CHECK_FALSE(parseFileHeader(page));
    // 너무 짧은 입력
    CHECK_FALSE(parseFileHeader(ConstByteSpan(page.data(), 100)));
}

TEST_CASE("page checksum and identity") {
    PageBuf page(4096);
    initPage(page, 7, PageType::Leaf);
    finalizePage(page, 7, 3);
    REQUIRE_OK(verifyPage(page, 7));
    CHECK_ERR(verifyPage(page, 8), ErrorCode::Corrupted); // 다른 위치에서 읽은 페이지
    page[4000] ^= std::byte{0x10};
    CHECK_ERR(verifyPage(page, 7), ErrorCode::ChecksumMismatch);
    PageBuf zero(4096);
    CHECK_FALSE(verifyPage(zero, 7));
}

TEST_CASE("WAL header round trip") {
    WalHeaderInfo w;
    w.pageSize = 4096;
    w.databaseId[0] = 9;
    w.generation = 12;
    w.startLsn = 345;
    auto bytes = encodeWalHeader(w);
    auto p = parseWalHeader(bytes);
    REQUIRE_OK(p);
    CHECK(p->generation == 12);
    CHECK(p->startLsn == 345);
    bytes[20] ^= std::byte{1};
    CHECK_FALSE(parseWalHeader(bytes));
}

TEST_CASE("WAL append and scan, incomplete tail is ignored") {
    auto mem = createMemoryStorage();
    auto file = mem->openFile("w", FileOpenOptions{FileOpenMode::CreateNew, true});
    REQUIRE_OK(file);
    std::array<u8, 16> id{};
    id[3] = 7;
    Wal wal(file->get(), 4096, id);
    REQUIRE_OK(wal.reset(1, 1));
    PageBuf p1(4096), p2(4096);
    initPage(p1, 1, PageType::Leaf);
    finalizePage(p1, 1, 1);
    initPage(p2, 2, PageType::Leaf);
    finalizePage(p2, 2, 1);
    REQUIRE_OK(wal.appendTransaction(1, {{1, &p1}, {2, &p2}}));
    REQUIRE_OK(wal.appendTransaction(2, {{2, &p2}}));
    const u64 goodEnd = wal.size();
    REQUIRE_OK(wal.appendTransaction(3, {{1, &p1}}));
    // 마지막 커밋 기록을 잘라 낸다
    REQUIRE_OK((*file)->truncate(wal.size() - 5));
    WalHeaderInfo h;
    h.pageSize = 4096;
    h.databaseId = id;
    h.generation = 1;
    h.startLsn = 1;
    auto scan = scanWal(**file, h, 1 << 30);
    REQUIRE_OK(scan);
    CHECK(scan->transactions == 2);
    CHECK(scan->lastTxId == 2);
    CHECK(scan->validEnd == goodEnd);
    CHECK(scan->discardedBytes > 0);
    CHECK(scan->pages.size() == 2);
    // 다른 세대로 읽으면 기록이 하나도 맞지 않는다 (체크섬 seed)
    h.generation = 2;
    auto other = scanWal(**file, h, 1 << 30);
    REQUIRE_OK(other);
    CHECK(other->transactions == 0);
    // 크기 한도
    h.generation = 1;
    CHECK_ERR(scanWal(**file, h, 1000), ErrorCode::LimitExceeded);
}

TEST_CASE("value codec limits (decompression bomb)") {
    if (!isCompressionSupported(ValueCompression::Zstd)) {
        CollectionOptions o;
        o.compression = ValueCompression::Zstd;
        std::string out;
        CHECK_ERR(decodeValue(std::string(16, '\x02'), true, DatabaseLimits{}, out), ErrorCode::UnsupportedFeature);
        return;
    }
    CollectionOptions o;
    o.compression = ValueCompression::Zstd;
    const std::string raw(1 << 20, 'z');
    auto enc = encodeValue(raw, o);
    REQUIRE_OK(enc);
    CHECK(enc->compressed);
    CHECK(enc->bytes.size() < raw.size() / 100);
    std::string out;
    REQUIRE_OK(decodeValue(enc->bytes, true, DatabaseLimits{}, out));
    CHECK(out == raw);
    DatabaseLimits small;
    small.maxCompressionOutputSize = 1000;
    CHECK_ERR(decodeValue(enc->bytes, true, small, out), ErrorCode::LimitExceeded);
    // originalSize 를 속인 헤더
    auto lie = enc->bytes;
    storeU32(reinterpret_cast<std::byte*>(lie.data()) + 4, 10);
    CHECK_FALSE(decodeValue(lie, true, DatabaseLimits{}, out));
    // 알 수 없는 알고리즘
    auto unknown = enc->bytes;
    unknown[0] = '\x09';
    CHECK_FALSE(decodeValue(unknown, true, DatabaseLimits{}, out));
    // 압축 이득이 없으면 원본 그대로
    std::string noise(500, '\0');
    std::mt19937_64 g(5);
    for (auto& ch : noise) {
        ch = static_cast<char>(g());
    }
    auto plain = encodeValue(noise, o);
    REQUIRE_OK(plain);
    CHECK_FALSE(plain->compressed);
}

TEST_CASE("node parser rejects malformed pages") {
    std::mt19937_64 g(5);
    PageBuf page(4096);
    for (int round = 0; round < 3000; ++round) {
        initPage(page, 3, (round % 2) ? PageType::Leaf : PageType::Internal);
        // 무작위 셀 수 · 슬롯
        storeU16(page.data() + 24, static_cast<u16>(g() % 600));
        for (int i = 0; i < 40; ++i) {
            page[56 + g() % 4000] = static_cast<std::byte>(g());
        }
        auto v = NodeView::parse(page, 3);
        if (v) {
            for (usize i = 0; i < v->count(); ++i) {
                (void)v->key(i); // 경계 안이어야 한다 (ASan)
            }
        }
    }
    CHECK(maxKeySizeForPage(4096) == 992);
    CHECK(maxKeySizeForPage(8192) == 2016);
}
