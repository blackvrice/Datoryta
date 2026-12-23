#include "page/PageFormat.hpp"

#include "core/Internal.hpp"

#include <algorithm>
#include <cstring>
#include <format>

#include <datoryta/core/Limits.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

u32 maxKeySizeForPage(u32 pageSize) noexcept {
    if (!detail::isSupportedPageSize(pageSize)) {
        return 0;
    }
    // 노드 헤더 56 바이트, 한 노드가 최소 4 셀 (슬롯 2 바이트 포함): maxCell = (pageSize - 56) / 4 - 2
    // 리프 셀 = 8 (헤더) + 키 + 8 (Overflow 참조) → 키 ≤ maxCell - 16
    const u32 maxCell = (pageSize - 56) / 4 - 2;
    return maxCell - 16;
}

} // namespace datoryta

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

bool isSupportedPageSize(u32 pageSize) noexcept {
    return pageSize == 4096 || pageSize == 8192 || pageSize == 16384 || pageSize == 32768 || pageSize == 65536;
}

bool hasFileMagic(ConstByteSpan bytes) noexcept {
    if (bytes.size() < kFileMagic.size()) {
        return false;
    }
    for (usize i = 0; i < kFileMagic.size(); ++i) {
        if (static_cast<u8>(bytes[i]) != kFileMagic[i]) {
            return false;
        }
    }
    return true;
}

// 레이아웃 (docs/FileFormat.md 2장)
namespace hdr {
// 0..7 은 매직 번호 (hasFileMagic)
constexpr usize FormatVersion = 8, MinReader = 10, HeaderSize = 12, PageSize = 16, Reserved0 = 20,
                DatabaseId = 24, Required = 40, Compat = 48, RoCompat = 56, PageCount = 64, FreeHead = 72,
                FreeCount = 80, CatalogRoot = 88, NextCollection = 96, LastTx = 104, WalGeneration = 112,
                CheckpointLsn = 120, Created = 128, CollectionCount = 136, ReservedStart = 144;
}

Result<FileHeader> parseFileHeader(ConstByteSpan b) {
    if (b.size() < kFileHeaderSize) {
        return makeError(ErrorCode::UnsupportedFormat, "file is too small to be a Datoryta database");
    }
    if (!hasFileMagic(b)) {
        return makeError(ErrorCode::UnsupportedFormat, "not a Datoryta database (magic number mismatch)");
    }
    const u32 stored = loadU32(b.data() + kHeaderChecksumOffset);
    const u32 actual = crc32c(b.first(kHeaderChecksumOffset));
    if (stored != actual) {
        return makeError(ErrorCode::ChecksumMismatch, "database header checksum mismatch", pageContext(0));
    }
    FileHeader h;
    h.formatVersion = loadU16(b.data() + hdr::FormatVersion);
    h.minReaderVersion = loadU16(b.data() + hdr::MinReader);
    const u32 headerSize = loadU32(b.data() + hdr::HeaderSize);
    h.pageSize = loadU32(b.data() + hdr::PageSize);
    if (h.minReaderVersion > kMaxReadableFormat) {
        return makeError(ErrorCode::UnsupportedFormat,
                         "database needs a newer Datoryta (min reader version " + std::to_string(h.minReaderVersion) +
                             ", this library reads " + std::to_string(kMaxReadableFormat) + ")");
    }
    if (h.formatVersion == 0) {
        return corrupted("invalid format version 0", pageContext(0));
    }
    if (headerSize != kFileHeaderSize) {
        return corrupted("invalid header size", pageContext(0));
    }
    if (!isSupportedPageSize(h.pageSize)) {
        return makeError(ErrorCode::UnsupportedFormat, "unsupported page size " + std::to_string(h.pageSize));
    }
    if (loadU32(b.data() + hdr::Reserved0) != 0) {
        return corrupted("reserved header field is not zero", pageContext(0));
    }
    std::memcpy(h.databaseId.data(), b.data() + hdr::DatabaseId, 16);
    h.requiredFeatures = loadU64(b.data() + hdr::Required);
    h.compatFeatures = loadU64(b.data() + hdr::Compat);
    h.readOnlyCompatFeatures = loadU64(b.data() + hdr::RoCompat);
    h.pageCount = loadU64(b.data() + hdr::PageCount);
    h.freeListHead = loadU64(b.data() + hdr::FreeHead);
    h.freePageCount = loadU64(b.data() + hdr::FreeCount);
    h.catalogRoot = loadU64(b.data() + hdr::CatalogRoot);
    h.nextCollectionId = loadU64(b.data() + hdr::NextCollection);
    h.lastCommittedTx = loadU64(b.data() + hdr::LastTx);
    h.walGeneration = loadU64(b.data() + hdr::WalGeneration);
    h.checkpointLsn = loadU64(b.data() + hdr::CheckpointLsn);
    h.createdUnixMs = loadU64(b.data() + hdr::Created);
    h.collectionCount = loadU64(b.data() + hdr::CollectionCount);
    for (usize i = hdr::ReservedStart; i < kHeaderChecksumOffset; ++i) {
        if (b[i] != std::byte{0}) {
            return corrupted("reserved header bytes are not zero", pageContext(0));
        }
    }
    if ((h.requiredFeatures & ~kKnownRequiredFeatures) != 0) {
        return makeError(ErrorCode::UnsupportedFeature,
                         std::format("database uses unknown required features ({:#x})", h.requiredFeatures & ~kKnownRequiredFeatures));
    }
    // 값 범위 (신뢰하지 않는 입력)
    if (h.pageCount < 2 || h.pageCount > (u64{1} << 48)) {
        return corrupted("invalid page count " + std::to_string(h.pageCount), pageContext(0));
    }
    if (h.freeListHead >= h.pageCount || h.catalogRoot == kNullPage || h.catalogRoot >= h.pageCount ||
        h.freePageCount >= h.pageCount || h.walGeneration == 0 || h.nextCollectionId == 0) {
        return corrupted("header page references are out of range", pageContext(0));
    }
    return h;
}

void writeFileHeader(const FileHeader& h, ByteSpan page) noexcept {
    std::fill(page.begin(), page.end(), std::byte{0});
    std::byte* b = page.data();
    for (usize i = 0; i < kFileMagic.size(); ++i) {
        b[i] = static_cast<std::byte>(kFileMagic[i]);
    }
    storeU16(b + hdr::FormatVersion, h.formatVersion);
    storeU16(b + hdr::MinReader, h.minReaderVersion);
    storeU32(b + hdr::HeaderSize, kFileHeaderSize);
    storeU32(b + hdr::PageSize, h.pageSize);
    std::memcpy(b + hdr::DatabaseId, h.databaseId.data(), 16);
    storeU64(b + hdr::Required, h.requiredFeatures);
    storeU64(b + hdr::Compat, h.compatFeatures);
    storeU64(b + hdr::RoCompat, h.readOnlyCompatFeatures);
    storeU64(b + hdr::PageCount, h.pageCount);
    storeU64(b + hdr::FreeHead, h.freeListHead);
    storeU64(b + hdr::FreeCount, h.freePageCount);
    storeU64(b + hdr::CatalogRoot, h.catalogRoot);
    storeU64(b + hdr::NextCollection, h.nextCollectionId);
    storeU64(b + hdr::LastTx, h.lastCommittedTx);
    storeU64(b + hdr::WalGeneration, h.walGeneration);
    storeU64(b + hdr::CheckpointLsn, h.checkpointLsn);
    storeU64(b + hdr::Created, h.createdUnixMs);
    storeU64(b + hdr::CollectionCount, h.collectionCount);
    storeU32(b + kHeaderChecksumOffset, crc32c(ConstByteSpan(b, kHeaderChecksumOffset)));
}

const char* pageTypeName(PageType t) noexcept {
    switch (t) {
    case PageType::Leaf: return "leaf";
    case PageType::Internal: return "internal";
    case PageType::Overflow: return "overflow";
    case PageType::Free: return "free";
    }
    return "unknown";
}

void initPage(ByteSpan page, PageId id, PageType type) noexcept {
    std::fill(page.begin(), page.end(), std::byte{0});
    page[4] = static_cast<std::byte>(type);
    page[5] = static_cast<std::byte>(kPageVersion);
    storeU64(page.data() + 8, id);
}

namespace {
u32 pageChecksum(ConstByteSpan page) noexcept {
    // 체크섬 필드 (0..4) 를 뺀 나머지 전체
    return crc32c(page.subspan(4));
}
} // namespace

void finalizePage(ByteSpan page, PageId id, u64 txId) noexcept {
    if (id == kHeaderPageId) {
        storeU32(page.data() + kHeaderChecksumOffset, crc32c(ConstByteSpan(page.data(), kHeaderChecksumOffset)));
        return;
    }
    storeU64(page.data() + 8, id);
    storeU64(page.data() + 16, txId);
    storeU32(page.data(), pageChecksum(page));
}

Status verifyPage(ConstByteSpan page, PageId expectedId) {
    if (expectedId == kHeaderPageId) {
        auto h = parseFileHeader(page);
        if (!h) {
            return std::unexpected(h.error());
        }
        return {};
    }
    if (page.size() < kPageHeaderSize) {
        return corrupted("page is truncated", pageContext(expectedId));
    }
    if (loadU32(page.data()) != pageChecksum(page)) {
        return makeError(ErrorCode::ChecksumMismatch, "page checksum mismatch", pageContext(expectedId));
    }
    const u64 id = loadU64(page.data() + 8);
    if (id != expectedId) {
        return corrupted("page id mismatch (stored " + std::to_string(id) + ")", pageContext(expectedId));
    }
    const auto type = static_cast<u8>(page[4]);
    if (type < 1 || type > 4) {
        return corrupted("unknown page type " + std::to_string(type), pageContext(expectedId));
    }
    if (static_cast<u8>(page[5]) != kPageVersion) {
        return makeError(ErrorCode::UnsupportedFormat, "unsupported page version", pageContext(expectedId));
    }
    return {};
}

} // namespace datoryta::detail
