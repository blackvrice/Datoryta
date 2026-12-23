#pragma once
// BufferPool — 커밋된 페이지 캐시 (LRU). docs/BufferPool.md
//
// - 캐시의 페이지 버퍼는 불변이다 (PageRef = shared_ptr<const>). 쓰기 트랜잭션은 사본을 바꾸고 커밋 때 새 버퍼로 바꿔 넣는다.
// - Pin: PageRef 를 들고 있는 동안. 교체는 다른 곳에서 쓰지 않는 (use_count == 1) 프레임만 고른다.
//   모두 고정돼 있으면 잠시 용량을 넘는다 (통계에 남는다).
// - Dirty: 커밋됐지만 데이터 파일에 아직 쓰지 않은 페이지. 교체 때 쓰기 전에 WAL 이 그 페이지의 LSN 까지 영속화되었는지
//   확인한다 (WAL 규칙 — ensureWalDurable). 읽기 전용 복구 오버레이 (pinnedDirty) 는 쓰지 않고 교체하지도 않는다.
// 스레드 안전: 모든 함수는 내부 뮤텍스로 보호된다.

#include <functional>
#include <list>
#include <mutex>
#include <unordered_map>

#include <datoryta/maintenance/Integrity.hpp>
#include <datoryta/storage/StorageBackend.hpp>

#include "page/PageFormat.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

class BufferPool {
public:
    // ensureWalDurable(lsn): 이 LSN 까지 WAL 을 동기화한다 (WAL 이 없으면 nullptr)
    BufferPool(StorageFile* file, u32 pageSize, u64 capacityPages, bool allowWrites,
               std::function<Status(u64)> ensureWalDurable);

    // 캐시에 없으면 데이터 파일에서 읽어 검증한다
    [[nodiscard]] Result<PageRef> get(PageId id);
    // 커밋된 새 버전 (dirty). lsn = 그 페이지를 담은 WAL 커밋의 LSN (WAL 없으면 0)
    [[nodiscard]] Status installCommitted(PageId id, PageRef page, u64 lsn);
    // 읽기 전용 복구 오버레이 — 교체 · 쓰기 대상이 아니다
    void installOverlay(PageId id, PageRef page);
    // 데이터 파일과 같은 내용의 새 버전 (체크포인트가 직접 쓴 헤더 페이지)
    void installClean(PageId id, PageRef page);
    // 모든 dirty 페이지를 데이터 파일에 쓴다 (ID 순). 동기화는 하지 않는다
    [[nodiscard]] Status flushAll();
    [[nodiscard]] u64 dirtyCount() const;
    [[nodiscard]] CacheStatistics statistics() const;
    [[nodiscard]] u64 pagesRead() const;
    [[nodiscard]] u64 pagesWritten() const;
    // 버전이 dirty 상태로 남아 있는 페이지의 사본 (백업용 — 디스크보다 새로운 페이지)
    [[nodiscard]] PageRef peekDirty(PageId id) const;

private:
    struct Frame {
        PageRef page;
        bool dirty = false;
        bool overlay = false;
        u64 lsn = 0;
        std::list<PageId>::iterator lru;
    };
    [[nodiscard]] Status evictIfNeeded();
    [[nodiscard]] Status writePage(PageId id, const PageBuf& page);
    void touch(Frame& f, PageId id);

    mutable std::mutex mutex_;
    StorageFile* file_;
    u32 pageSize_;
    u64 capacity_;
    bool allowWrites_;
    std::function<Status(u64)> ensureWalDurable_;
    std::unordered_map<PageId, Frame> frames_;
    std::list<PageId> lru_; // 앞 = 최근
    u64 dirty_ = 0;
    u64 hits_ = 0, misses_ = 0, evictions_ = 0, dirtyEvictions_ = 0, pagesRead_ = 0, pagesWritten_ = 0;
};

} // namespace datoryta::detail
