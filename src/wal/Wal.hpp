#pragma once
// Write-Ahead Log. docs/WAL.md
//
// 파일 <db>-wal: 헤더 64 바이트 + 기록들.
// 헤더: 0 magic "\x89DWAL\r\n\x1A" · 8 u16 version · 10 u16 reserved · 12 u32 pageSize · 16 u8[16] databaseId ·
//       32 u64 generation · 40 u64 startLsn · 48 u64 reserved · 56 u32 reserved · 60 u32 CRC-32C([0,60))
// 기록: 0 u32 CRC-32C(seed = 세대, [4, 32 + payload)) · 4 u8 type · 5 u8 0 · 6 u16 0 · 8 u32 payloadLength ·
//       12 u32 0 · 16 u64 lsn · 24 u64 txId · 32 payload
//   PageImage (1): u64 pageId · u64 0 · page[pageSize]  (커밋 직전의 전체 페이지 이미지 — redo 전용)
//   Commit    (2): u32 imageCount · u32 0 · u64 commitUnixMs
// 한 트랜잭션의 기록은 연속하고 Commit 으로 끝난다. LSN 은 startLsn 부터 1 씩 늘어난다.
// 복구는 첫 무효 기록 (CRC · 길이 · LSN · 순서 위반 · 파일 끝) 에서 멈추고, Commit 이 있는 트랜잭션만 적용한다.

#include <array>
#include <map>
#include <vector>

#include <datoryta/database/Options.hpp>

#include "page/PageFormat.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

inline constexpr u32 kWalHeaderSize = 64;
inline constexpr u32 kWalRecordHeaderSize = 32;
inline constexpr u16 kWalVersion = 1;

struct WalHeaderInfo {
    u32 pageSize = 0;
    std::array<u8, 16> databaseId{};
    u64 generation = 0;
    u64 startLsn = 1;
};

[[nodiscard]] std::array<std::byte, kWalHeaderSize> encodeWalHeader(const WalHeaderInfo& info) noexcept;
[[nodiscard]] Result<WalHeaderInfo> parseWalHeader(ConstByteSpan bytes);

struct WalScanResult {
    WalHeaderInfo header;
    std::map<PageId, PageBuf> pages; // 커밋된 트랜잭션의 마지막 이미지
    u64 transactions = 0;
    u64 lastTxId = 0;
    u64 nextLsn = 1;
    u64 validEnd = kWalHeaderSize; // 마지막 커밋 기록의 끝
    u64 fileSize = 0;
    u64 discardedBytes = 0;        // validEnd 뒤 (불완전 · 커밋되지 않음 · 무효)
};

// 헤더를 이미 확인한 WAL 의 기록을 읽는다. maxWalSize 를 넘으면 LimitExceeded
[[nodiscard]] Result<WalScanResult> scanWal(StorageFile& file, const WalHeaderInfo& header, u64 maxWalSize);

class Wal {
public:
    Wal(StorageFile* file, u32 pageSize, std::array<u8, 16> databaseId) noexcept
        : file_(file), pageSize_(pageSize), databaseId_(databaseId) {}

    // 새 세대로 비운다: 헤더를 쓰고 헤더 길이로 자른 뒤 동기화
    [[nodiscard]] Status reset(u64 generation, u64 startLsn);
    // 커밋된 트랜잭션 하나를 붙인다 (동기화하지 않는다). 커밋 기록의 LSN
    [[nodiscard]] Result<u64> appendTransaction(u64 txId, const std::vector<std::pair<PageId, const PageBuf*>>& pages);
    [[nodiscard]] Status syncTo(u64 lsn);
    [[nodiscard]] Status sync();
    [[nodiscard]] u64 size() const noexcept { return end_; }
    [[nodiscard]] u64 generation() const noexcept { return generation_; }
    [[nodiscard]] u64 nextLsn() const noexcept { return nextLsn_; }
    [[nodiscard]] u64 syncedLsn() const noexcept { return syncedLsn_; }
    [[nodiscard]] u64 bytesWritten() const noexcept { return bytesWritten_; }

private:
    StorageFile* file_;
    u32 pageSize_;
    std::array<u8, 16> databaseId_;
    u64 generation_ = 0;
    u64 nextLsn_ = 1;
    u64 end_ = 0;
    u64 appendedLsn_ = 0;
    u64 syncedLsn_ = 0;
    u64 bytesWritten_ = 0;
};

} // namespace datoryta::detail
