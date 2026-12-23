#pragma once
// 데이터베이스 파일 포맷 — 파일 헤더 (페이지 0) · 공통 페이지 헤더 · 체크섬. docs/FileFormat.md
// 모든 다중 바이트 정수는 리틀 엔디언 고정 폭이다 (구조체 메모리 배치를 저장하지 않는다).

#include <array>
#include <memory>
#include <vector>

#include <datoryta/core/Error.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

using PageId = u64;
using PageBuf = std::vector<std::byte>;
using PageRef = std::shared_ptr<const PageBuf>;

inline constexpr PageId kHeaderPageId = 0;
inline constexpr PageId kNullPage = 0; // 자식 · 형제 · 다음 포인터의 "없음" (페이지 0 은 헤더라 가리킬 일이 없다)

// ---- 파일 헤더 (페이지 0 의 처음 256 바이트) ----
inline constexpr std::array<u8, 8> kFileMagic = {0x89, 'D', 'A', 'T', 'Y', '\r', '\n', 0x1A};
inline constexpr u32 kFileHeaderSize = 256;
inline constexpr u32 kHeaderChecksumOffset = 252;
inline constexpr u16 kFormatVersion = 1;       // 이 라이브러리가 쓰는 포맷
inline constexpr u16 kMinReaderVersion = 1;    // 이 라이브러리가 쓴 파일을 읽을 수 있는 최소 리더
inline constexpr u16 kMaxReadableFormat = 1;   // 이 라이브러리가 이해하는 최신 포맷

// 필수 기능 (모르면 열지 않는다)
inline constexpr u64 kFeatureValueCompression = u64{1} << 0; // 압축된 값이 기록된 적이 있다
inline constexpr u64 kKnownRequiredFeatures = kFeatureValueCompression;
// 읽기 전용 호환 기능 (모르면 읽기 전용으로만 연다) · 호환 기능 (모르면 무시) — 0.1.0 은 정의된 것이 없다
inline constexpr u64 kKnownReadOnlyCompatFeatures = 0;

struct FileHeader {
    u16 formatVersion = kFormatVersion;
    u16 minReaderVersion = kMinReaderVersion;
    u32 pageSize = 4096;
    std::array<u8, 16> databaseId{};
    u64 requiredFeatures = 0;
    u64 compatFeatures = 0;
    u64 readOnlyCompatFeatures = 0;
    u64 pageCount = 0;        // 페이지 0 포함
    u64 freeListHead = kNullPage;
    u64 freePageCount = 0;
    u64 catalogRoot = kNullPage;
    u64 nextCollectionId = 1;
    u64 lastCommittedTx = 0;
    u64 walGeneration = 1;    // 이 상태와 짝인 WAL 세대 (docs/WAL.md)
    u64 checkpointLsn = 0;    // 마지막 체크포인트가 반영한 WAL LSN
    u64 createdUnixMs = 0;
    u64 collectionCount = 0;
};

[[nodiscard]] bool isSupportedPageSize(u32 pageSize) noexcept;
[[nodiscard]] bool hasFileMagic(ConstByteSpan bytes) noexcept;
// 헤더 검증: 매직 · 체크섬 · 버전 · 페이지 크기 · 필수 기능 · 값 범위
[[nodiscard]] Result<FileHeader> parseFileHeader(ConstByteSpan bytes);
// page 는 페이지 0 전체 (pageSize). 헤더 뒤는 0 으로 채운다
void writeFileHeader(const FileHeader& header, ByteSpan page) noexcept;

// ---- 공통 페이지 헤더 (페이지 1 이상, 24 바이트) ----
//   0 u32 checksum (CRC-32C, 이 필드를 0 으로 두고 페이지 전체)
//   4 u8  type   5 u8 version   6 u16 flags   8 u64 pageId   16 u64 txId (마지막으로 바꾼 트랜잭션)
enum class PageType : u8 {
    Leaf = 1,
    Internal = 2,
    Overflow = 3,
    Free = 4,
};
inline constexpr u32 kPageHeaderSize = 24;
inline constexpr u8 kPageVersion = 1;

[[nodiscard]] const char* pageTypeName(PageType t) noexcept;
[[nodiscard]] inline PageType pageTypeOf(ConstByteSpan page) noexcept { return static_cast<PageType>(page[4]); }
// 새 페이지 버퍼: 0 으로 채우고 공통 헤더 (type · version · id) 를 쓴다
void initPage(ByteSpan page, PageId id, PageType type) noexcept;
// 체크섬 · txId 를 채운다 (커밋 직전). 페이지 0 은 헤더 체크섬을 다시 계산한다
void finalizePage(ByteSpan page, PageId id, u64 txId) noexcept;
// 디스크 · WAL 에서 읽은 페이지 검증: 체크섬 · ID · 종류 · 버전
[[nodiscard]] Status verifyPage(ConstByteSpan page, PageId expectedId);

// ---- Free 페이지: 공통 헤더 + 24 u64 next ----
inline constexpr u32 kFreeNextOffset = 24;

// ---- Overflow 페이지: 공통 헤더 + 24 u32 dataLength + 28 u32 reserved + 32 u64 next + 40 u64 owner, 데이터 48~ ----
inline constexpr u32 kOverflowHeaderSize = 48;
[[nodiscard]] inline u32 overflowCapacity(u32 pageSize) noexcept { return pageSize - kOverflowHeaderSize; }

} // namespace datoryta::detail
