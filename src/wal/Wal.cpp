#include "wal/Wal.hpp"

#include "core/Internal.hpp"
#include "core/TestHooks.hpp"

#include <chrono>
#include <cstring>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

namespace testing {
std::atomic<CrashHook> g_crashHook{nullptr};
std::atomic<i64> g_tornWriteBytes{0};
} // namespace testing

namespace {
constexpr std::array<u8, 8> kWalMagic = {0x89, 'D', 'W', 'A', 'L', '\r', '\n', 0x1A};
constexpr u8 kTypePageImage = 1;
constexpr u8 kTypeCommit = 2;
constexpr u32 kCommitPayload = 16;

u32 seedOf(u64 generation) noexcept {
    const u32 s = static_cast<u32>(generation) ^ static_cast<u32>(generation >> 32) ^ 0x9E3779B9u;
    return s == 0 ? 1u : s;
}

void writeRecordHeader(std::byte* p, u8 type, u32 payloadLen, u64 lsn, u64 txId) noexcept {
    std::memset(p, 0, kWalRecordHeaderSize);
    p[4] = static_cast<std::byte>(type);
    storeU32(p + 8, payloadLen);
    storeU64(p + 16, lsn);
    storeU64(p + 24, txId);
}
void sealRecord(std::byte* p, usize totalLen, u64 generation) noexcept {
    storeU32(p, crc32c(ConstByteSpan(p + 4, totalLen - 4), seedOf(generation)));
}
} // namespace

std::array<std::byte, kWalHeaderSize> encodeWalHeader(const WalHeaderInfo& info) noexcept {
    std::array<std::byte, kWalHeaderSize> h{};
    for (usize i = 0; i < kWalMagic.size(); ++i) {
        h[i] = static_cast<std::byte>(kWalMagic[i]);
    }
    storeU16(h.data() + 8, kWalVersion);
    storeU32(h.data() + 12, info.pageSize);
    std::memcpy(h.data() + 16, info.databaseId.data(), 16);
    storeU64(h.data() + 32, info.generation);
    storeU64(h.data() + 40, info.startLsn);
    storeU32(h.data() + 60, crc32c(ConstByteSpan(h.data(), 60)));
    return h;
}

Result<WalHeaderInfo> parseWalHeader(ConstByteSpan b) {
    if (b.size() < kWalHeaderSize) {
        return corrupted("WAL header is truncated");
    }
    for (usize i = 0; i < kWalMagic.size(); ++i) {
        if (static_cast<u8>(b[i]) != kWalMagic[i]) {
            return makeError(ErrorCode::UnsupportedFormat, "not a Datoryta WAL (magic mismatch)");
        }
    }
    if (loadU32(b.data() + 60) != crc32c(b.first(60))) {
        return makeError(ErrorCode::ChecksumMismatch, "WAL header checksum mismatch");
    }
    if (loadU16(b.data() + 8) != kWalVersion) {
        return makeError(ErrorCode::UnsupportedFormat, "unsupported WAL version");
    }
    WalHeaderInfo info;
    info.pageSize = loadU32(b.data() + 12);
    std::memcpy(info.databaseId.data(), b.data() + 16, 16);
    info.generation = loadU64(b.data() + 32);
    info.startLsn = loadU64(b.data() + 40);
    if (!isSupportedPageSize(info.pageSize) || info.generation == 0 || info.startLsn == 0) {
        return corrupted("WAL header fields out of range");
    }
    return info;
}

Result<WalScanResult> scanWal(StorageFile& file, const WalHeaderInfo& header, u64 maxWalSize) {
    WalScanResult r;
    r.header = header;
    r.nextLsn = header.startLsn;
    auto size = file.size();
    if (!size) {
        return std::unexpected(size.error());
    }
    r.fileSize = *size;
    if (r.fileSize > maxWalSize) {
        return makeError(ErrorCode::LimitExceeded, "WAL is larger than limits.maxWalSize");
    }
    const u32 imagePayload = 16 + header.pageSize;
    const u32 seed = seedOf(header.generation);
    std::vector<std::byte> buf(kWalRecordHeaderSize + imagePayload);
    std::map<PageId, PageBuf> pending;
    u64 pendingTx = 0;
    u64 pos = kWalHeaderSize;
    u64 lsn = header.startLsn;
    for (;;) {
        if (pos + kWalRecordHeaderSize > r.fileSize) {
            break;
        }
        auto n = file.readAt(pos, ByteSpan(buf.data(), kWalRecordHeaderSize));
        if (!n) {
            return std::unexpected(n.error());
        }
        if (*n != kWalRecordHeaderSize) {
            break;
        }
        const u8 type = static_cast<u8>(buf[4]);
        const u32 payload = loadU32(buf.data() + 8);
        const u64 recLsn = loadU64(buf.data() + 16);
        const u64 txId = loadU64(buf.data() + 24);
        if ((type == kTypePageImage && payload != imagePayload) || (type == kTypeCommit && payload != kCommitPayload) ||
            (type != kTypePageImage && type != kTypeCommit) || recLsn != lsn) {
            break;
        }
        if (pos + kWalRecordHeaderSize + payload > r.fileSize) {
            break;
        }
        auto m = file.readAt(pos + kWalRecordHeaderSize, ByteSpan(buf.data() + kWalRecordHeaderSize, payload));
        if (!m) {
            return std::unexpected(m.error());
        }
        if (*m != payload) {
            break;
        }
        const usize total = kWalRecordHeaderSize + payload;
        if (loadU32(buf.data()) != crc32c(ConstByteSpan(buf.data() + 4, total - 4), seed)) {
            break;
        }
        // 트랜잭션 경계: 한 트랜잭션의 기록은 연속하고 ID 는 늘어난다
        if (txId <= r.lastTxId || (pendingTx != 0 && txId != pendingTx)) {
            break;
        }
        if (type == kTypePageImage) {
            const PageId pageId = loadU64(buf.data() + kWalRecordHeaderSize);
            ConstByteSpan image(buf.data() + kWalRecordHeaderSize + 16, header.pageSize);
            if (!verifyPage(image, pageId)) {
                break; // CRC 는 맞지만 페이지가 무효 — 쓰는 쪽의 버그 또는 손상
            }
            pendingTx = txId;
            pending[pageId].assign(image.begin(), image.end());
        } else {
            const u32 count = loadU32(buf.data() + kWalRecordHeaderSize);
            if (count != pending.size()) {
                break;
            }
            for (auto& [id, page] : pending) {
                r.pages[id] = std::move(page);
            }
            pending.clear();
            pendingTx = 0;
            r.lastTxId = txId;
            ++r.transactions;
            r.validEnd = pos + total;
            r.nextLsn = lsn + 1;
        }
        pos += total;
        ++lsn;
    }
    r.discardedBytes = r.fileSize > r.validEnd ? r.fileSize - r.validEnd : 0;
    return r;
}

Status Wal::reset(u64 generation, u64 startLsn) {
    WalHeaderInfo info;
    info.pageSize = pageSize_;
    info.databaseId = databaseId_;
    info.generation = generation;
    info.startLsn = startLsn;
    const auto h = encodeWalHeader(info);
    // 헤더를 먼저 새 세대로 (이전 세대 기록은 CRC seed · LSN 이 맞지 않아 무효), 그다음 자른다
    if (auto s = file_->writeAt(0, h); !s) {
        return s;
    }
    if (auto s = file_->truncate(kWalHeaderSize); !s) {
        return s;
    }
    if (auto s = file_->sync(); !s) {
        return s;
    }
    generation_ = generation;
    nextLsn_ = startLsn;
    appendedLsn_ = startLsn - 1;
    syncedLsn_ = startLsn - 1;
    end_ = kWalHeaderSize;
    return {};
}

Result<u64> Wal::appendTransaction(u64 txId, const std::vector<std::pair<PageId, const PageBuf*>>& pages) {
    const usize imageRecord = kWalRecordHeaderSize + 16 + pageSize_;
    const usize total = pages.size() * imageRecord + kWalRecordHeaderSize + kCommitPayload;
    std::vector<std::byte> buf(total);
    u64 lsn = nextLsn_;
    usize at = 0;
    for (const auto& [id, page] : pages) {
        std::byte* p = buf.data() + at;
        writeRecordHeader(p, kTypePageImage, 16 + pageSize_, lsn++, txId);
        storeU64(p + kWalRecordHeaderSize, id);
        std::memcpy(p + kWalRecordHeaderSize + 16, page->data(), pageSize_);
        sealRecord(p, imageRecord, generation_);
        at += imageRecord;
    }
    std::byte* c = buf.data() + at;
    writeRecordHeader(c, kTypeCommit, kCommitPayload, lsn, txId);
    storeU32(c + kWalRecordHeaderSize, static_cast<u32>(pages.size()));
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch());
    storeU64(c + kWalRecordHeaderSize + 8, static_cast<u64>(now.count()));
    sealRecord(c, kWalRecordHeaderSize + kCommitPayload, generation_);
    const u64 commitLsn = lsn;

    testing::crashPoint("wal.before_write");
    if (const i64 torn = testing::g_tornWriteBytes.load(); torn > 0) {
        // 시험: 일부만 쓰고 멈춘다 (부분 쓰기 · 찢어진 Commit 기록)
        const usize n = std::min<usize>(static_cast<usize>(torn), buf.size());
        (void)file_->writeAt(end_, ConstByteSpan(buf.data(), n));
        (void)file_->sync();
        testing::crashPoint("wal.torn_write");
    }
    if (auto s = file_->writeAt(end_, buf); !s) {
        return std::unexpected(s.error());
    }
    testing::crashPoint("wal.after_write");
    end_ += buf.size();
    bytesWritten_ += buf.size();
    nextLsn_ = commitLsn + 1;
    appendedLsn_ = commitLsn;
    return commitLsn;
}

Status Wal::syncTo(u64 lsn) {
    if (lsn <= syncedLsn_) {
        return {};
    }
    return sync();
}

Status Wal::sync() {
    if (syncedLsn_ >= appendedLsn_) {
        return {};
    }
    testing::crashPoint("wal.before_sync");
    if (auto s = file_->sync(); !s) {
        return s;
    }
    syncedLsn_ = appendedLsn_;
    testing::crashPoint("wal.after_sync");
    return {};
}

} // namespace datoryta::detail
