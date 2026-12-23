#include "buffer/BufferPool.hpp"

#include "core/Internal.hpp"
#include "core/TestHooks.hpp"

#include <algorithm>
#include <vector>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

BufferPool::BufferPool(StorageFile* file, u32 pageSize, u64 capacityPages, bool allowWrites,
                       std::function<Status(u64)> ensureWalDurable)
    : file_(file), pageSize_(pageSize), capacity_(std::max<u64>(capacityPages, 16)), allowWrites_(allowWrites),
      ensureWalDurable_(std::move(ensureWalDurable)) {}

void BufferPool::touch(Frame& f, PageId id) {
    lru_.erase(f.lru);
    lru_.push_front(id);
    f.lru = lru_.begin();
}

Result<PageRef> BufferPool::get(PageId id) {
    std::lock_guard lock(mutex_);
    if (auto it = frames_.find(id); it != frames_.end()) {
        ++hits_;
        touch(it->second, id);
        return it->second.page;
    }
    ++misses_;
    auto buf = std::make_shared<PageBuf>(pageSize_);
    u64 offset = 0;
    if (mulOverflows(id, pageSize_, offset)) {
        return corrupted("page offset overflows", pageContext(id));
    }
    auto n = file_->readAt(offset, *buf);
    if (!n) {
        return std::unexpected(n.error());
    }
    if (*n != pageSize_) {
        return corrupted("page lies beyond the end of the database file (short read)", pageContext(id));
    }
    if (auto v = verifyPage(*buf, id); !v) {
        return std::unexpected(v.error());
    }
    ++pagesRead_;
    lru_.push_front(id);
    Frame f;
    f.page = buf;
    f.lru = lru_.begin();
    frames_.emplace(id, std::move(f));
    if (auto e = evictIfNeeded(); !e) {
        return std::unexpected(e.error());
    }
    return PageRef(buf);
}

Status BufferPool::installCommitted(PageId id, PageRef page, u64 lsn) {
    std::lock_guard lock(mutex_);
    auto it = frames_.find(id);
    if (it == frames_.end()) {
        lru_.push_front(id);
        Frame f;
        f.lru = lru_.begin();
        it = frames_.emplace(id, std::move(f)).first;
    } else {
        touch(it->second, id);
    }
    Frame& f = it->second;
    if (!f.dirty) {
        ++dirty_;
    }
    f.page = std::move(page);
    f.dirty = true;
    f.lsn = lsn;
    return evictIfNeeded();
}

void BufferPool::installOverlay(PageId id, PageRef page) {
    std::lock_guard lock(mutex_);
    auto it = frames_.find(id);
    if (it == frames_.end()) {
        lru_.push_front(id);
        Frame f;
        f.lru = lru_.begin();
        it = frames_.emplace(id, std::move(f)).first;
    }
    it->second.page = std::move(page);
    it->second.overlay = true;
}

void BufferPool::installClean(PageId id, PageRef page) {
    std::lock_guard lock(mutex_);
    auto it = frames_.find(id);
    if (it == frames_.end()) {
        lru_.push_front(id);
        Frame f;
        f.lru = lru_.begin();
        it = frames_.emplace(id, std::move(f)).first;
    }
    if (it->second.dirty) {
        --dirty_;
    }
    it->second.page = std::move(page);
    it->second.dirty = false;
}

Status BufferPool::writePage(PageId id, const PageBuf& page) {
    if (!allowWrites_) {
        return makeError(ErrorCode::ReadOnly, "buffer pool is read-only");
    }
    u64 offset = 0;
    if (mulOverflows(id, pageSize_, offset)) {
        return corrupted("page offset overflows", pageContext(id));
    }
    testing::crashPoint("data.before_page_write");
    if (auto w = file_->writeAt(offset, page); !w) {
        return w;
    }
    ++pagesWritten_;
    return {};
}

Status BufferPool::evictIfNeeded() {
    if (frames_.size() <= capacity_) {
        return {};
    }
    auto it = lru_.end();
    while (frames_.size() > capacity_ && it != lru_.begin()) {
        --it;
        const PageId id = *it;
        Frame& f = frames_.at(id);
        if (f.overlay || f.page.use_count() > 1) {
            continue; // 고정 · 오버레이
        }
        if (f.dirty) {
            if (!allowWrites_) {
                continue;
            }
            // WAL 규칙: 이 페이지를 담은 WAL 기록이 영속화되기 전에는 데이터 파일에 쓰지 않는다
            if (ensureWalDurable_) {
                if (auto s = ensureWalDurable_(f.lsn); !s) {
                    return s;
                }
            }
            if (auto s = writePage(id, *f.page); !s) {
                return s;
            }
            --dirty_;
            ++dirtyEvictions_;
        }
        ++evictions_;
        it = lru_.erase(it);
        frames_.erase(id);
    }
    return {};
}

Status BufferPool::flushAll() {
    std::lock_guard lock(mutex_);
    std::vector<PageId> ids;
    ids.reserve(dirty_);
    for (auto& [id, f] : frames_) {
        if (f.dirty) {
            ids.push_back(id);
        }
    }
    std::sort(ids.begin(), ids.end());
    for (PageId id : ids) {
        Frame& f = frames_.at(id);
        if (auto s = writePage(id, *f.page); !s) {
            return s;
        }
        testing::crashPoint("checkpoint.page_written");
        f.dirty = false;
        --dirty_;
    }
    return {};
}

u64 BufferPool::dirtyCount() const {
    std::lock_guard lock(mutex_);
    return dirty_;
}

CacheStatistics BufferPool::statistics() const {
    std::lock_guard lock(mutex_);
    CacheStatistics s;
    s.capacityPages = capacity_;
    s.cachedPages = frames_.size();
    s.dirtyPages = dirty_;
    s.hits = hits_;
    s.misses = misses_;
    s.evictions = evictions_;
    s.dirtyEvictions = dirtyEvictions_;
    return s;
}

u64 BufferPool::pagesRead() const {
    std::lock_guard lock(mutex_);
    return pagesRead_;
}
u64 BufferPool::pagesWritten() const {
    std::lock_guard lock(mutex_);
    return pagesWritten_;
}

PageRef BufferPool::peekDirty(PageId id) const {
    std::lock_guard lock(mutex_);
    auto it = frames_.find(id);
    if (it == frames_.end() || !(it->second.dirty || it->second.overlay)) {
        return nullptr;
    }
    return it->second.page;
}

} // namespace datoryta::detail
