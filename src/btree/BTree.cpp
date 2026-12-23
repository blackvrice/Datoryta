#include "btree/BTree.hpp"

#include "core/Internal.hpp"
#include "record/ValueCodec.hpp"

#include <algorithm>
#include <cstring>

#include <datoryta/core/KeyEncoding.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

namespace {

// ---- 노드 헤더 오프셋 ----
constexpr usize kCountOff = 24;
constexpr usize kLink1Off = 32;
constexpr usize kLink2Off = 40;
constexpr usize kOwnerOff = 48;
// Overflow
constexpr usize kOvLenOff = 24;
constexpr usize kOvNextOff = 32;
constexpr usize kOvOwnerOff = 40;

int cmp(std::string_view a, std::string_view b) noexcept { return compareKeys(a, b); }

} // namespace

// ===================================================================================== NodeView

Result<NodeView> NodeView::parse(ConstByteSpan page, PageId id) {
    NodeView v;
    v.page_ = page;
    v.id_ = id;
    const auto type = pageTypeOf(page);
    if (type != PageType::Leaf && type != PageType::Internal) {
        return corrupted(std::string("expected a B+ tree node, found a ") + pageTypeName(type) + " page",
                         pageContext(id));
    }
    v.leaf_ = type == PageType::Leaf;
    v.count_ = loadU16(page.data() + kCountOff);
    v.link1_ = loadU64(page.data() + kLink1Off);
    v.link2_ = loadU64(page.data() + kLink2Off);
    v.owner_ = loadU64(page.data() + kOwnerOff);
    const usize size = page.size();
    const usize slotsEnd = kNodeHeaderSize + 2 * v.count_;
    if (slotsEnd > size) {
        return corrupted("cell count exceeds the page", pageContext(id));
    }
    if (!v.leaf_ && (v.link1_ == kNullPage || v.link2_ != 0)) {
        return corrupted("internal node has an invalid leftmost child", pageContext(id));
    }
    usize used = 0;
    for (usize i = 0; i < v.count_; ++i) {
        const usize off = loadU16(page.data() + kNodeHeaderSize + 2 * i);
        const usize header = v.leaf_ ? kLeafCellHeader : kInternalCellHeader;
        if (off < slotsEnd || off + header > size) {
            return corrupted("cell offset out of bounds", pageContext(id));
        }
        const std::byte* c = page.data() + off;
        const usize keyLen = loadU16(c);
        if (keyLen == 0) {
            return corrupted("empty key in node", pageContext(id));
        }
        usize cellLen = header + keyLen;
        if (v.leaf_) {
            const u8 flags = static_cast<u8>(c[2]);
            if ((flags & ~kCellKnownFlags) != 0 || c[3] != std::byte{0}) {
                return corrupted("unknown leaf cell flags", pageContext(id));
            }
            const u32 stored = loadU32(c + 4);
            if (flags & kCellOverflow) {
                cellLen += 8;
                if (off + cellLen > size || loadU64(c + header + keyLen) == kNullPage || stored == 0) {
                    return corrupted("invalid overflow reference", pageContext(id));
                }
            } else {
                cellLen += stored;
            }
        } else {
            if (loadU64(c + 2) == kNullPage) {
                return corrupted("internal cell has a null child", pageContext(id));
            }
        }
        if (off + cellLen > size) {
            return corrupted("cell extends past the end of the page", pageContext(id));
        }
        used += cellLen + 2;
    }
    v.used_ = used;
    return v;
}

const std::byte* NodeView::cell(usize i) const noexcept {
    return page_.data() + loadU16(page_.data() + kNodeHeaderSize + 2 * i);
}

std::string_view NodeView::key(usize i) const noexcept {
    const std::byte* c = cell(i);
    const usize header = leaf_ ? kLeafCellHeader : kInternalCellHeader;
    return {reinterpret_cast<const char*>(c + header), loadU16(c)};
}
u8 NodeView::flags(usize i) const noexcept { return static_cast<u8>(cell(i)[2]); }
u32 NodeView::storedSize(usize i) const noexcept { return loadU32(cell(i) + 4); }
std::string_view NodeView::inlineValue(usize i) const noexcept {
    const std::byte* c = cell(i);
    const usize keyLen = loadU16(c);
    return {reinterpret_cast<const char*>(c + kLeafCellHeader + keyLen), loadU32(c + 4)};
}
PageId NodeView::overflowPage(usize i) const noexcept {
    const std::byte* c = cell(i);
    return loadU64(c + kLeafCellHeader + loadU16(c));
}
PageId NodeView::child(usize i) const noexcept { return i == 0 ? link1_ : loadU64(cell(i - 1) + 2); }

usize NodeView::lowerBound(std::string_view k) const noexcept {
    usize lo = 0, hi = count_;
    while (lo < hi) {
        const usize mid = lo + (hi - lo) / 2;
        if (cmp(key(mid), k) < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}
usize NodeView::upperBound(std::string_view k) const noexcept {
    usize lo = 0, hi = count_;
    while (lo < hi) {
        const usize mid = lo + (hi - lo) / 2;
        if (cmp(key(mid), k) <= 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

// ===================================================================================== 변경용 노드

namespace {

struct LeafEntry {
    std::string key;
    u8 flags = 0;
    u32 storedSize = 0;
    std::string inlineValue;
    PageId overflow = kNullPage;

    [[nodiscard]] usize cellSize() const noexcept {
        return kLeafCellHeader + key.size() + ((flags & kCellOverflow) ? 8 : inlineValue.size());
    }
};

struct Node {
    PageId id = kNullPage;
    bool leaf = true;
    u64 owner = 0;
    PageId next = kNullPage; // leaf
    PageId prev = kNullPage; // leaf
    std::vector<LeafEntry> entries;   // leaf
    std::vector<std::string> keys;    // internal
    std::vector<PageId> children;     // internal (keys.size() + 1, 빈 노드는 0)

    [[nodiscard]] usize used() const noexcept {
        usize u = 0;
        if (leaf) {
            for (const auto& e : entries) {
                u += e.cellSize() + 2;
            }
        } else {
            for (const auto& k : keys) {
                u += kInternalCellHeader + k.size() + 2;
            }
        }
        return u;
    }
    [[nodiscard]] bool empty() const noexcept { return leaf ? entries.empty() : children.empty(); }
};

Node decode(const NodeView& v) {
    Node n;
    n.id = v.id();
    n.leaf = v.isLeaf();
    n.owner = v.owner();
    if (n.leaf) {
        n.next = v.link1();
        n.prev = v.link2();
        n.entries.resize(v.count());
        for (usize i = 0; i < v.count(); ++i) {
            auto& e = n.entries[i];
            e.key.assign(v.key(i));
            e.flags = v.flags(i);
            e.storedSize = v.storedSize(i);
            if (e.flags & kCellOverflow) {
                e.overflow = v.overflowPage(i);
            } else {
                e.inlineValue.assign(v.inlineValue(i));
            }
        }
    } else {
        n.keys.reserve(v.count());
        n.children.reserve(v.count() + 1);
        n.children.push_back(v.child(0));
        for (usize i = 0; i < v.count(); ++i) {
            n.keys.emplace_back(v.key(i));
            n.children.push_back(v.child(i + 1));
        }
    }
    return n;
}

[[nodiscard]] bool fits(const Node& n, u32 pageSize) noexcept { return kNodeHeaderSize + n.used() <= pageSize; }

void encode(const Node& n, ByteSpan page) {
    initPage(page, n.id, n.leaf ? PageType::Leaf : PageType::Internal);
    std::byte* p = page.data();
    const usize count = n.leaf ? n.entries.size() : n.keys.size();
    storeU16(p + kCountOff, static_cast<u16>(count));
    storeU64(p + kOwnerOff, n.owner);
    if (n.leaf) {
        storeU64(p + kLink1Off, n.next);
        storeU64(p + kLink2Off, n.prev);
    } else {
        storeU64(p + kLink1Off, n.children.empty() ? kNullPage : n.children[0]);
    }
    usize end = page.size();
    for (usize i = 0; i < count; ++i) {
        if (n.leaf) {
            const auto& e = n.entries[i];
            const usize len = e.cellSize();
            end -= len;
            std::byte* c = p + end;
            storeU16(c, static_cast<u16>(e.key.size()));
            c[2] = static_cast<std::byte>(e.flags);
            c[3] = std::byte{0};
            storeU32(c + 4, e.storedSize);
            std::memcpy(c + kLeafCellHeader, e.key.data(), e.key.size());
            if (e.flags & kCellOverflow) {
                storeU64(c + kLeafCellHeader + e.key.size(), e.overflow);
            } else if (!e.inlineValue.empty()) {
                std::memcpy(c + kLeafCellHeader + e.key.size(), e.inlineValue.data(), e.inlineValue.size());
            }
        } else {
            const auto& k = n.keys[i];
            const usize len = kInternalCellHeader + k.size();
            end -= len;
            std::byte* c = p + end;
            storeU16(c, static_cast<u16>(k.size()));
            storeU64(c + 2, n.children[i + 1]);
            std::memcpy(c + kInternalCellHeader, k.data(), k.size());
        }
        storeU16(p + kNodeHeaderSize + 2 * i, static_cast<u16>(end));
    }
}

Status writeNode(PageContext& ctx, const Node& n) {
    if (!fits(n, ctx.pageSize())) {
        return makeError(ErrorCode::InternalError, "node does not fit its page", pageContext(n.id));
    }
    // 방어: 잘못된 노드를 커밋하지 않는다 (트랜잭션이 실패 상태가 된다)
    const bool emptyKey = n.leaf ? std::ranges::any_of(n.entries, [](const LeafEntry& e) { return e.key.empty(); })
                                 : std::ranges::any_of(n.keys, [](const std::string& k) { return k.empty(); });
    if (emptyKey || (!n.leaf && n.children.size() != n.keys.size() + 1)) {
        return makeError(ErrorCode::InternalError, "refusing to write a malformed B+ tree node", pageContext(n.id));
    }
    auto buf = ctx.mutate(n.id);
    if (!buf) {
        return std::unexpected(buf.error());
    }
    encode(n, **buf);
    return {};
}

Result<PageRef> readChecked(PageContext& ctx, PageId id) {
    if (id == kNullPage || id >= ctx.pageCount()) {
        return corrupted("page reference out of range", pageContext(id));
    }
    return ctx.read(id);
}

Result<Node> readNode(PageContext& ctx, PageId id, u64 owner) {
    auto page = readChecked(ctx, id);
    if (!page) {
        return std::unexpected(page.error());
    }
    auto v = NodeView::parse(**page, id);
    if (!v) {
        return std::unexpected(v.error());
    }
    if (v->owner() != owner) {
        return corrupted("node belongs to another tree", pageContext(id));
    }
    return decode(*v);
}

// 리프 형제 포인터만 고친다 (link1 = next, link2 = prev)
Status patchLeafLink(PageContext& ctx, PageId id, usize offset, PageId value, u64 owner) {
    if (id == kNullPage) {
        return {};
    }
    auto page = readChecked(ctx, id);
    if (!page) {
        return std::unexpected(page.error());
    }
    if (pageTypeOf(**page) != PageType::Leaf || loadU64((*page)->data() + kOwnerOff) != owner) {
        return corrupted("leaf sibling link points to a foreign page", pageContext(id));
    }
    auto buf = ctx.mutate(id);
    if (!buf) {
        return std::unexpected(buf.error());
    }
    storeU64((*buf)->data() + offset, value);
    return {};
}

// ---- Overflow 사슬 ----
Result<PageId> writeOverflow(PageContext& ctx, std::string_view data, u64 owner) {
    const u32 cap = overflowCapacity(ctx.pageSize());
    const u64 pages = overflowPageCount(data.size(), ctx.pageSize());
    std::vector<PageId> ids;
    ids.reserve(static_cast<usize>(pages));
    for (u64 i = 0; i < pages; ++i) {
        auto id = ctx.allocate(PageType::Overflow);
        if (!id) {
            return std::unexpected(id.error());
        }
        ids.push_back(*id);
    }
    for (u64 i = 0; i < pages; ++i) {
        auto buf = ctx.mutate(ids[i]);
        if (!buf) {
            return std::unexpected(buf.error());
        }
        std::byte* p = (*buf)->data();
        const usize at = static_cast<usize>(i * cap);
        const usize len = std::min<usize>(cap, data.size() - at);
        storeU32(p + kOvLenOff, static_cast<u32>(len));
        storeU64(p + kOvNextOff, i + 1 < pages ? ids[i + 1] : kNullPage);
        storeU64(p + kOvOwnerOff, owner);
        std::memcpy(p + kOverflowHeaderSize, data.data() + at, len);
    }
    return ids.front();
}

// 사슬을 따라가며 visit(page, dataSpan). 길이 · 종류 · 소유자 · 끝 검사 (순환 방어: 페이지 수가 크기로 정해진다)
template <class F>
Status walkOverflow(PageContext& ctx, PageId first, u64 storedSize, u64 owner, F&& visit) {
    const u32 cap = overflowCapacity(ctx.pageSize());
    const u64 pages = overflowPageCount(storedSize, ctx.pageSize());
    PageId id = first;
    u64 remaining = storedSize;
    for (u64 i = 0; i < pages; ++i) {
        auto page = readChecked(ctx, id);
        if (!page) {
            return std::unexpected(page.error());
        }
        const std::byte* p = (*page)->data();
        if (pageTypeOf(**page) != PageType::Overflow || loadU64(p + kOvOwnerOff) != owner) {
            return corrupted("overflow chain points to a foreign page", pageContext(id));
        }
        const u32 len = loadU32(p + kOvLenOff);
        const u64 expected = std::min<u64>(cap, remaining);
        const PageId next = loadU64(p + kOvNextOff);
        if (len != expected || (i + 1 < pages) != (next != kNullPage)) {
            return corrupted("overflow chain length mismatch", pageContext(id));
        }
        if (auto s = visit(id, std::string_view(reinterpret_cast<const char*>(p + kOverflowHeaderSize), len)); !s) {
            return s;
        }
        remaining -= len;
        id = next;
    }
    return {};
}

Status freeOverflow(PageContext& ctx, PageId first, u64 storedSize, u64 owner) {
    std::vector<PageId> ids;
    auto s = walkOverflow(ctx, first, storedSize, owner, [&](PageId id, std::string_view) -> Status {
        ids.push_back(id);
        return {};
    });
    if (!s) {
        return s;
    }
    for (PageId id : ids) {
        if (auto r = ctx.release(id); !r) {
            return r;
        }
    }
    return {};
}

struct PathStep {
    PageId id;
    usize childIndex;
};

// 루트에서 key 가 들어갈 리프까지 내려간다 (경로 기록). 높이 · 소유자 · 종류 검사
Result<PageId> descend(PageContext& ctx, const TreeHandle& tree, std::string_view key, std::vector<PathStep>* path,
                       PageRef* leafPage) {
    PageId id = tree.root;
    for (u32 depth = 0;; ++depth) {
        if (depth >= ctx.limits().maxTraversalDepth) {
            return corrupted("B+ tree deeper than maxTraversalDepth (cycle?)", pageContext(id));
        }
        auto page = readChecked(ctx, id);
        if (!page) {
            return std::unexpected(page.error());
        }
        auto v = NodeView::parse(**page, id);
        if (!v) {
            return std::unexpected(v.error());
        }
        if (v->owner() != tree.owner) {
            return corrupted("node belongs to another tree", pageContext(id));
        }
        if (v->isLeaf()) {
            if (leafPage) {
                *leafPage = *page;
            }
            return id;
        }
        const usize idx = v->upperBound(key);
        if (path) {
            path->push_back({id, idx});
        }
        id = v->child(idx);
    }
}

void removeChild(Node& parent, usize idx) {
    if (idx == 0) {
        parent.children.erase(parent.children.begin());
        if (!parent.keys.empty()) {
            parent.keys.erase(parent.keys.begin());
        }
    } else {
        parent.keys.erase(parent.keys.begin() + static_cast<std::ptrdiff_t>(idx - 1));
        parent.children.erase(parent.children.begin() + static_cast<std::ptrdiff_t>(idx));
    }
}

// 균형 맞추기 (erase 뒤): cur 는 수정됐지만 아직 쓰지 않은 노드, level = path 에서의 깊이 (path.size() = 루트부터 부모들)
Status rebalance(PageContext& ctx, TreeHandle& tree, std::vector<PathStep>& path, Node cur) {
    const u32 pageSize = ctx.pageSize();
    const usize underfull = (pageSize - kNodeHeaderSize) / 4;
    for (;;) {
        if (path.empty()) {
            // 루트
            if (!cur.leaf && cur.keys.empty()) {
                if (cur.children.empty()) {
                    return makeError(ErrorCode::InternalError, "root lost all children", pageContext(cur.id));
                }
                PageId newRoot = cur.children.front();
                if (auto r = ctx.release(cur.id); !r) {
                    return r;
                }
                // 키 없는 내부 노드가 이어지면 계속 접는다
                for (u32 guard = 0; guard < ctx.limits().maxTraversalDepth; ++guard) {
                    auto page = readChecked(ctx, newRoot);
                    if (!page) {
                        return std::unexpected(page.error());
                    }
                    auto v = NodeView::parse(**page, newRoot);
                    if (!v) {
                        return std::unexpected(v.error());
                    }
                    if (v->isLeaf() || v->count() != 0) {
                        break;
                    }
                    const PageId child = v->child(0);
                    if (auto r = ctx.release(newRoot); !r) {
                        return r;
                    }
                    newRoot = child;
                }
                tree.root = newRoot;
                return {};
            }
            return writeNode(ctx, cur);
        }
        const PathStep step = path.back();
        path.pop_back();
        if (cur.empty()) {
            if (cur.leaf) {
                if (auto s = patchLeafLink(ctx, cur.prev, kLink1Off, cur.next, tree.owner); !s) {
                    return s;
                }
                if (auto s = patchLeafLink(ctx, cur.next, kLink2Off, cur.prev, tree.owner); !s) {
                    return s;
                }
            }
            if (auto r = ctx.release(cur.id); !r) {
                return r;
            }
            auto parent = readNode(ctx, step.id, tree.owner);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            removeChild(*parent, step.childIndex);
            cur = std::move(*parent);
            continue;
        }
        if (cur.used() < underfull) {
            auto parent = readNode(ctx, step.id, tree.owner);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            const usize idx = step.childIndex;
            std::optional<Node> left, right;
            usize rightIdx = 0;
            if (idx + 1 < parent->children.size()) {
                auto r = readNode(ctx, parent->children[idx + 1], tree.owner);
                if (!r) {
                    return std::unexpected(r.error());
                }
                left = std::move(cur);
                right = std::move(*r);
                rightIdx = idx + 1;
            } else if (idx > 0) {
                auto l = readNode(ctx, parent->children[idx - 1], tree.owner);
                if (!l) {
                    return std::unexpected(l.error());
                }
                left = std::move(*l);
                right = std::move(cur);
                rightIdx = idx;
            } else {
                return writeNode(ctx, cur);
            }
            if (left->leaf != right->leaf) {
                return corrupted("siblings at the same level have different node types", pageContext(left->id));
            }
            // 복사로 합친다: 합칠 수 없으면 left · right 를 그대로 써야 하므로 옮기지 (move) 않는다
            Node merged = *left;
            if (merged.leaf) {
                merged.entries.insert(merged.entries.end(), right->entries.begin(), right->entries.end());
                merged.next = right->next;
            } else {
                merged.keys.push_back(parent->keys[rightIdx - 1]);
                merged.keys.insert(merged.keys.end(), right->keys.begin(), right->keys.end());
                merged.children.insert(merged.children.end(), right->children.begin(), right->children.end());
            }
            if (!fits(merged, pageSize)) {
                // 합칠 수 없다 — 수정된 쪽 (원래 cur) 만 쓴다. 형제가 충분히 차 있으므로 트리는 여전히 올바르다
                return writeNode(ctx, rightIdx == idx + 1 ? *left : *right);
            }
            if (merged.leaf) {
                if (auto s = patchLeafLink(ctx, merged.next, kLink2Off, merged.id, tree.owner); !s) {
                    return s;
                }
            }
            if (auto s = writeNode(ctx, merged); !s) {
                return s;
            }
            if (auto r = ctx.release(right->id); !r) {
                return r;
            }
            removeChild(*parent, rightIdx);
            cur = std::move(*parent);
            continue;
        }
        return writeNode(ctx, cur);
    }
}

// 리프 i 번째 항목 위치에서 시작해 비어 있지 않은 리프를 찾는다
Result<std::optional<LeafPosition>> settle(PageContext& ctx, LeafPosition pos, u64 owner, bool forward) {
    // 형제 사슬 길이는 페이지 수를 넘을 수 없다 (순환 방어)
    for (u64 guard = 0; guard <= ctx.pageCount(); ++guard) {
        auto v = NodeView::parse(*pos.page, pos.id);
        if (!v) {
            return std::unexpected(v.error());
        }
        if (pos.index < v->count()) {
            return pos;
        }
        const PageId nextId = forward ? v->link1() : v->link2();
        if (nextId == kNullPage) {
            return std::nullopt;
        }
        auto page = readChecked(ctx, nextId);
        if (!page) {
            return std::unexpected(page.error());
        }
        auto nv = NodeView::parse(**page, nextId);
        if (!nv) {
            return std::unexpected(nv.error());
        }
        if (!nv->isLeaf() || nv->owner() != owner) {
            return corrupted("leaf sibling link points to a foreign page", pageContext(nextId));
        }
        pos.page = *page;
        pos.id = nextId;
        // 앞으로: 첫 항목. 뒤로: 마지막 항목 (빈 리프면 count() 와 같은 0 → 다음 반복에서 다시 이전으로)
        pos.index = forward ? 0 : (nv->count() == 0 ? 0 : nv->count() - 1);
    }
    return corrupted("leaf sibling chain does not terminate (cycle)");
}

} // namespace

// ===================================================================================== BTree

Result<PageId> BTree::create(PageContext& ctx, u64 owner) {
    auto id = ctx.allocate(PageType::Leaf);
    if (!id) {
        return std::unexpected(id.error());
    }
    Node n;
    n.id = *id;
    n.leaf = true;
    n.owner = owner;
    if (auto s = writeNode(ctx, n); !s) {
        return std::unexpected(s.error());
    }
    return *id;
}

Result<std::optional<FoundValue>> BTree::find(PageContext& ctx, const TreeHandle& tree, std::string_view key) {
    PageRef leaf;
    auto id = descend(ctx, tree, key, nullptr, &leaf);
    if (!id) {
        return std::unexpected(id.error());
    }
    auto v = NodeView::parse(*leaf, *id);
    if (!v) {
        return std::unexpected(v.error());
    }
    const usize i = v->lowerBound(key);
    if (i >= v->count() || v->key(i) != key) {
        return std::optional<FoundValue>{};
    }
    FoundValue f;
    f.page = leaf;
    f.flags = v->flags(i);
    f.storedSize = v->storedSize(i);
    if (f.flags & kCellOverflow) {
        f.overflow = v->overflowPage(i);
    } else {
        f.inlineValue = v->inlineValue(i);
    }
    return std::optional<FoundValue>(std::move(f));
}

Status BTree::readStored(PageContext& ctx, const FoundValue& value, u64 owner, std::string& out) {
    out.clear();
    if (!(value.flags & kCellOverflow)) {
        out.assign(value.inlineValue);
        return {};
    }
    out.reserve(value.storedSize);
    return walkOverflow(ctx, value.overflow, value.storedSize, owner, [&](PageId, std::string_view chunk) -> Status {
        out.append(chunk);
        return {};
    });
}

Result<PutOutcome> BTree::put(PageContext& ctx, TreeHandle& tree, std::string_view key, std::string_view stored,
                              bool compressed, PutMode mode) {
    const u32 pageSize = ctx.pageSize();
    if (key.empty() || key.size() > maxKeySizeForPage(pageSize)) {
        return makeError(ErrorCode::InvalidArgument, "key size out of range for this page size");
    }
    if (stored.size() > 0xFFFFFFFFull) {
        return makeError(ErrorCode::LimitExceeded, "stored value exceeds 4 GiB");
    }
    std::vector<PathStep> path;
    auto leafId = descend(ctx, tree, key, &path, nullptr);
    if (!leafId) {
        return std::unexpected(leafId.error());
    }
    auto leafNode = readNode(ctx, *leafId, tree.owner);
    if (!leafNode) {
        return std::unexpected(leafNode.error());
    }
    Node leaf = std::move(*leafNode);
    auto it = std::lower_bound(leaf.entries.begin(), leaf.entries.end(), key,
                               [](const LeafEntry& e, std::string_view k) { return cmp(e.key, k) < 0; });
    const bool exists = it != leaf.entries.end() && it->key == key;
    if (exists && mode == PutMode::InsertOnly) {
        return makeError(ErrorCode::AlreadyExists, "key already exists");
    }
    if (!exists && mode == PutMode::UpdateOnly) {
        return makeError(ErrorCode::NotFound, "key not found");
    }

    LeafEntry entry;
    entry.key.assign(key);
    entry.storedSize = static_cast<u32>(stored.size());
    entry.flags = compressed ? kCellCompressed : 0;
    if (kLeafCellHeader + key.size() + stored.size() <= maxCellSize(pageSize)) {
        entry.inlineValue.assign(stored);
    } else {
        auto first = writeOverflow(ctx, stored, tree.owner);
        if (!first) {
            return std::unexpected(first.error());
        }
        entry.flags |= kCellOverflow;
        entry.overflow = *first;
    }
    if (exists) {
        if (it->flags & kCellOverflow) {
            if (auto s = freeOverflow(ctx, it->overflow, it->storedSize, tree.owner); !s) {
                return std::unexpected(s.error());
            }
        }
        *it = std::move(entry);
    } else {
        leaf.entries.insert(it, std::move(entry));
    }

    if (fits(leaf, pageSize)) {
        if (auto s = writeNode(ctx, leaf); !s) {
            return std::unexpected(s.error());
        }
        return exists ? PutOutcome::Replaced : PutOutcome::Inserted;
    }

    // ---- 리프 분할: 바이트 기준 절반 ----
    auto rightId = ctx.allocate(PageType::Leaf);
    if (!rightId) {
        return std::unexpected(rightId.error());
    }
    Node right;
    right.id = *rightId;
    right.leaf = true;
    right.owner = tree.owner;
    {
        const usize total = leaf.used();
        usize acc = 0, split = 0;
        while (split < leaf.entries.size() - 1 && acc + leaf.entries[split].cellSize() + 2 <= total / 2) {
            acc += leaf.entries[split].cellSize() + 2;
            ++split;
        }
        split = std::clamp<usize>(split, 1, leaf.entries.size() - 1);
        right.entries.assign(std::make_move_iterator(leaf.entries.begin() + static_cast<std::ptrdiff_t>(split)),
                             std::make_move_iterator(leaf.entries.end()));
        leaf.entries.erase(leaf.entries.begin() + static_cast<std::ptrdiff_t>(split), leaf.entries.end());
    }
    right.next = leaf.next;
    right.prev = leaf.id;
    leaf.next = right.id;
    if (auto s = patchLeafLink(ctx, right.next, kLink2Off, right.id, tree.owner); !s) {
        return std::unexpected(s.error());
    }
    if (!fits(leaf, pageSize) || !fits(right, pageSize)) {
        return makeError(ErrorCode::InternalError, "leaf split did not produce fitting halves", pageContext(leaf.id));
    }
    if (auto s = writeNode(ctx, leaf); !s) {
        return std::unexpected(s.error());
    }
    if (auto s = writeNode(ctx, right); !s) {
        return std::unexpected(s.error());
    }
    std::string sep = right.entries.front().key;
    PageId newChild = right.id;

    // ---- 부모로 전파 ----
    while (!path.empty()) {
        const PathStep step = path.back();
        path.pop_back();
        auto parentNode = readNode(ctx, step.id, tree.owner);
        if (!parentNode) {
            return std::unexpected(parentNode.error());
        }
        Node parent = std::move(*parentNode);
        parent.keys.insert(parent.keys.begin() + static_cast<std::ptrdiff_t>(step.childIndex), sep);
        parent.children.insert(parent.children.begin() + static_cast<std::ptrdiff_t>(step.childIndex + 1), newChild);
        if (fits(parent, pageSize)) {
            if (auto s = writeNode(ctx, parent); !s) {
                return std::unexpected(s.error());
            }
            return exists ? PutOutcome::Replaced : PutOutcome::Inserted;
        }
        // 내부 노드 분할: 가운데 키가 위로
        auto newId = ctx.allocate(PageType::Internal);
        if (!newId) {
            return std::unexpected(newId.error());
        }
        const usize total = parent.used();
        usize acc = 0, m = 0;
        while (m < parent.keys.size() - 1 && acc + kInternalCellHeader + parent.keys[m].size() + 2 <= total / 2) {
            acc += kInternalCellHeader + parent.keys[m].size() + 2;
            ++m;
        }
        m = std::clamp<usize>(m, 1, parent.keys.size() - 2);
        Node rightInternal;
        rightInternal.id = *newId;
        rightInternal.leaf = false;
        rightInternal.owner = tree.owner;
        std::string up = parent.keys[m];
        rightInternal.keys.assign(parent.keys.begin() + static_cast<std::ptrdiff_t>(m + 1), parent.keys.end());
        rightInternal.children.assign(parent.children.begin() + static_cast<std::ptrdiff_t>(m + 1),
                                      parent.children.end());
        parent.keys.resize(m);
        parent.children.resize(m + 1);
        if (!fits(parent, pageSize) || !fits(rightInternal, pageSize)) {
            return makeError(ErrorCode::InternalError, "internal split did not produce fitting halves",
                             pageContext(parent.id));
        }
        if (auto s = writeNode(ctx, parent); !s) {
            return std::unexpected(s.error());
        }
        if (auto s = writeNode(ctx, rightInternal); !s) {
            return std::unexpected(s.error());
        }
        sep = std::move(up);
        newChild = rightInternal.id;
    }

    // ---- 루트 분할: 새 루트 ----
    auto rootId = ctx.allocate(PageType::Internal);
    if (!rootId) {
        return std::unexpected(rootId.error());
    }
    Node root;
    root.id = *rootId;
    root.leaf = false;
    root.owner = tree.owner;
    root.keys.push_back(std::move(sep));
    root.children = {tree.root, newChild};
    if (auto s = writeNode(ctx, root); !s) {
        return std::unexpected(s.error());
    }
    tree.root = root.id;
    return exists ? PutOutcome::Replaced : PutOutcome::Inserted;
}

Result<bool> BTree::erase(PageContext& ctx, TreeHandle& tree, std::string_view key) {
    if (key.empty()) {
        return false;
    }
    std::vector<PathStep> path;
    auto leafId = descend(ctx, tree, key, &path, nullptr);
    if (!leafId) {
        return std::unexpected(leafId.error());
    }
    auto leafNode = readNode(ctx, *leafId, tree.owner);
    if (!leafNode) {
        return std::unexpected(leafNode.error());
    }
    Node leaf = std::move(*leafNode);
    auto it = std::lower_bound(leaf.entries.begin(), leaf.entries.end(), key,
                               [](const LeafEntry& e, std::string_view k) { return cmp(e.key, k) < 0; });
    if (it == leaf.entries.end() || it->key != key) {
        return false;
    }
    if (it->flags & kCellOverflow) {
        if (auto s = freeOverflow(ctx, it->overflow, it->storedSize, tree.owner); !s) {
            return std::unexpected(s.error());
        }
    }
    leaf.entries.erase(it);
    if (auto s = rebalance(ctx, tree, path, std::move(leaf)); !s) {
        return std::unexpected(s.error());
    }
    return true;
}

Status BTree::destroy(PageContext& ctx, const TreeHandle& tree) {
    std::vector<std::pair<PageId, u32>> stack{{tree.root, 0}};
    u64 visited = 0;
    while (!stack.empty()) {
        auto [id, depth] = stack.back();
        stack.pop_back();
        if (++visited > ctx.pageCount() || depth >= ctx.limits().maxTraversalDepth) {
            return corrupted("tree traversal does not terminate (cycle)", pageContext(id));
        }
        auto page = readChecked(ctx, id);
        if (!page) {
            return std::unexpected(page.error());
        }
        auto v = NodeView::parse(**page, id);
        if (!v) {
            return std::unexpected(v.error());
        }
        if (v->owner() != tree.owner) {
            return corrupted("node belongs to another tree", pageContext(id));
        }
        if (v->isLeaf()) {
            for (usize i = 0; i < v->count(); ++i) {
                if (v->flags(i) & kCellOverflow) {
                    if (auto s = freeOverflow(ctx, v->overflowPage(i), v->storedSize(i), tree.owner); !s) {
                        return s;
                    }
                }
            }
        } else {
            for (usize i = 0; i <= v->count(); ++i) {
                stack.emplace_back(v->child(i), depth + 1);
            }
        }
        if (auto r = ctx.release(id); !r) {
            return r;
        }
    }
    return {};
}

// ---- 커서 ----

Result<std::optional<LeafPosition>> BTree::seekGE(PageContext& ctx, const TreeHandle& tree, std::string_view key) {
    LeafPosition pos;
    auto id = descend(ctx, tree, key, nullptr, &pos.page);
    if (!id) {
        return std::unexpected(id.error());
    }
    pos.id = *id;
    auto v = NodeView::parse(*pos.page, pos.id);
    if (!v) {
        return std::unexpected(v.error());
    }
    pos.index = v->lowerBound(key);
    return settle(ctx, std::move(pos), tree.owner, true);
}

Result<std::optional<LeafPosition>> BTree::seekLE(PageContext& ctx, const TreeHandle& tree, std::string_view key) {
    LeafPosition pos;
    auto id = descend(ctx, tree, key, nullptr, &pos.page);
    if (!id) {
        return std::unexpected(id.error());
    }
    pos.id = *id;
    auto v = NodeView::parse(*pos.page, pos.id);
    if (!v) {
        return std::unexpected(v.error());
    }
    const usize ub = v->upperBound(key); // key 이하인 항목 수
    if (ub > 0) {
        pos.index = ub - 1;
        return std::optional<LeafPosition>(std::move(pos));
    }
    // 이 리프에 없다 — 이전 리프의 마지막
    const PageId prevId = v->link2();
    if (prevId == kNullPage) {
        return std::optional<LeafPosition>{};
    }
    auto page = readChecked(ctx, prevId);
    if (!page) {
        return std::unexpected(page.error());
    }
    auto pv = NodeView::parse(**page, prevId);
    if (!pv) {
        return std::unexpected(pv.error());
    }
    if (!pv->isLeaf() || pv->owner() != tree.owner) {
        return corrupted("leaf sibling link points to a foreign page", pageContext(prevId));
    }
    LeafPosition p2{*page, prevId, pv->count() == 0 ? 0 : pv->count() - 1};
    if (pv->count() == 0) {
        return settle(ctx, std::move(p2), tree.owner, false);
    }
    return std::optional<LeafPosition>(std::move(p2));
}

Result<std::optional<LeafPosition>> BTree::first(PageContext& ctx, const TreeHandle& tree) {
    PageId id = tree.root;
    for (u32 depth = 0;; ++depth) {
        if (depth >= ctx.limits().maxTraversalDepth) {
            return corrupted("B+ tree deeper than maxTraversalDepth (cycle?)", pageContext(id));
        }
        auto page = readChecked(ctx, id);
        if (!page) {
            return std::unexpected(page.error());
        }
        auto v = NodeView::parse(**page, id);
        if (!v) {
            return std::unexpected(v.error());
        }
        if (v->owner() != tree.owner) {
            return corrupted("node belongs to another tree", pageContext(id));
        }
        if (v->isLeaf()) {
            return settle(ctx, LeafPosition{*page, id, 0}, tree.owner, true);
        }
        id = v->child(0);
    }
}

Result<std::optional<LeafPosition>> BTree::last(PageContext& ctx, const TreeHandle& tree) {
    PageId id = tree.root;
    for (u32 depth = 0;; ++depth) {
        if (depth >= ctx.limits().maxTraversalDepth) {
            return corrupted("B+ tree deeper than maxTraversalDepth (cycle?)", pageContext(id));
        }
        auto page = readChecked(ctx, id);
        if (!page) {
            return std::unexpected(page.error());
        }
        auto v = NodeView::parse(**page, id);
        if (!v) {
            return std::unexpected(v.error());
        }
        if (v->owner() != tree.owner) {
            return corrupted("node belongs to another tree", pageContext(id));
        }
        if (v->isLeaf()) {
            if (v->count() == 0) {
                return settle(ctx, LeafPosition{*page, id, 0}, tree.owner, false);
            }
            return std::optional<LeafPosition>(LeafPosition{*page, id, v->count() - 1});
        }
        id = v->child(v->count());
    }
}

Result<bool> BTree::next(PageContext& ctx, LeafPosition& pos, u64 owner) {
    LeafPosition p = pos;
    ++p.index;
    auto r = settle(ctx, std::move(p), owner, true);
    if (!r) {
        return std::unexpected(r.error());
    }
    if (!*r) {
        return false;
    }
    pos = std::move(**r);
    return true;
}

Result<bool> BTree::prev(PageContext& ctx, LeafPosition& pos, u64 owner) {
    if (pos.index > 0) {
        --pos.index;
        return true;
    }
    auto v = NodeView::parse(*pos.page, pos.id);
    if (!v) {
        return std::unexpected(v.error());
    }
    const PageId prevId = v->link2();
    if (prevId == kNullPage) {
        return false;
    }
    auto page = readChecked(ctx, prevId);
    if (!page) {
        return std::unexpected(page.error());
    }
    auto pv = NodeView::parse(**page, prevId);
    if (!pv) {
        return std::unexpected(pv.error());
    }
    if (!pv->isLeaf() || pv->owner() != owner) {
        return corrupted("leaf sibling link points to a foreign page", pageContext(prevId));
    }
    LeafPosition p2{*page, prevId, pv->count() == 0 ? 0 : pv->count() - 1};
    if (pv->count() == 0) {
        auto r = settle(ctx, std::move(p2), owner, false);
        if (!r) {
            return std::unexpected(r.error());
        }
        if (!*r) {
            return false;
        }
        pos = std::move(**r);
        return true;
    }
    pos = std::move(p2);
    return true;
}

Result<NodeView> BTree::view(const LeafPosition& pos) { return NodeView::parse(*pos.page, pos.id); }

// ===================================================================================== 검증

namespace {

struct Verifier {
    PageContext& ctx;
    BTree::VerifyContext& vc;
    u64 owner;
    BTree::TreeStats stats;
    std::vector<PageId> leaves; // 왼쪽부터
    std::optional<u32> leafDepth;
    bool stop = false;

    void issue(ErrorCode code, PageId page, std::string message) {
        if (vc.issues->size() >= vc.maxIssues) {
            stop = true;
            return;
        }
        vc.issues->push_back(IntegrityIssue{code, page, vc.collection, std::move(message)});
        if (vc.issues->size() >= vc.maxIssues) {
            stop = true;
        }
    }

    // 페이지 회계: 처음 보면 true, 이미 다른 곳에서 쓰였으면 문제
    bool claim(PageId id) {
        if (!vc.pageOwnerMap) {
            return true;
        }
        if (id >= vc.pageOwnerMap->size()) {
            issue(ErrorCode::Corrupted, id, "page id beyond page count");
            return false;
        }
        if ((*vc.pageOwnerMap)[id] != 0) {
            issue(ErrorCode::Corrupted, id, "page is referenced more than once");
            return false;
        }
        (*vc.pageOwnerMap)[id] = 1;
        return true;
    }

    // [lo, hi) 범위 (nullopt = 무한)
    Status visit(PageId id, u32 depth, const std::optional<std::string>& lo, const std::optional<std::string>& hi) {
        if (stop) {
            return {};
        }
        if (depth >= ctx.limits().maxTraversalDepth) {
            issue(ErrorCode::Corrupted, id, "tree deeper than maxTraversalDepth");
            return {};
        }
        if (id == kNullPage || id >= ctx.pageCount()) {
            issue(ErrorCode::Corrupted, id, "child reference out of range");
            return {};
        }
        if (!claim(id)) {
            return {};
        }
        auto page = ctx.read(id);
        if (!page) {
            if (page.error().code == ErrorCode::IoError) {
                return std::unexpected(page.error());
            }
            issue(page.error().code, id, page.error().message);
            return {};
        }
        auto v = NodeView::parse(**page, id);
        if (!v) {
            issue(v.error().code, id, v.error().message);
            return {};
        }
        if (v->owner() != owner) {
            issue(ErrorCode::Corrupted, id, "node owner mismatch");
            return {};
        }
        for (usize i = 0; i < v->count(); ++i) {
            const auto k = v->key(i);
            if (i > 0 && cmp(v->key(i - 1), k) >= 0) {
                issue(ErrorCode::Corrupted, id, "keys are not in strictly increasing order");
                break;
            }
            if ((lo && cmp(k, *lo) < 0) || (hi && cmp(k, *hi) >= 0)) {
                issue(ErrorCode::Corrupted, id, "key outside the separator bounds of its parent");
                break;
            }
        }
        if (v->isLeaf()) {
            ++stats.leafPages;
            if (!leafDepth) {
                leafDepth = depth;
            } else if (*leafDepth != depth) {
                issue(ErrorCode::Corrupted, id, "leaves at different depths");
            }
            if (v->count() == 0 && depth != 0) {
                issue(ErrorCode::Corrupted, id, "empty non-root leaf");
            }
            leaves.push_back(id);
            for (usize i = 0; i < v->count() && !stop; ++i) {
                ++stats.records;
                stats.keyBytes += v->key(i).size();
                stats.storedBytes += v->storedSize(i);
                if (v->flags(i) & kCellOverflow) {
                    u64 pages = 0;
                    std::string value;
                    auto s = walkOverflow(ctx, v->overflowPage(i), v->storedSize(i), owner,
                                          [&](PageId ov, std::string_view chunk) -> Status {
                                              ++pages;
                                              claim(ov);
                                              if (vc.readValues) {
                                                  value.append(chunk);
                                              }
                                              return {};
                                          });
                    stats.overflowPages += pages;
                    if (!s) {
                        issue(s.error().code, v->overflowPage(i), "overflow chain: " + s.error().message);
                        continue;
                    }
                    if (vc.readValues && (v->flags(i) & kCellCompressed)) {
                        std::string raw;
                        if (auto d = decodeValue(value, true, ctx.limits(), raw);
                            !d && d.error().code != ErrorCode::UnsupportedFeature) {
                            issue(d.error().code, id, "compressed value: " + d.error().message);
                        }
                    }
                } else if (vc.readValues && (v->flags(i) & kCellCompressed)) {
                    std::string raw;
                    if (auto d = decodeValue(v->inlineValue(i), true, ctx.limits(), raw);
                        !d && d.error().code != ErrorCode::UnsupportedFeature) {
                        issue(d.error().code, id, "compressed value: " + d.error().message);
                    }
                }
            }
            return {};
        }
        ++stats.internalPages;
        stats.height = std::max(stats.height, depth + 2);
        const PageRef keep = *page; // 자식 방문 동안 키 뷰를 붙잡는다
        for (usize i = 0; i <= v->count() && !stop; ++i) {
            std::optional<std::string> clo = i == 0 ? lo : std::optional<std::string>(std::string(v->key(i - 1)));
            std::optional<std::string> chi = i == v->count() ? hi : std::optional<std::string>(std::string(v->key(i)));
            if (auto s = visit(v->child(i), depth + 1, clo, chi); !s) {
                return s;
            }
        }
        return {};
    }

    Status checkLeafChain() {
        for (usize i = 0; i < leaves.size() && !stop; ++i) {
            auto page = ctx.read(leaves[i]);
            if (!page) {
                return std::unexpected(page.error());
            }
            auto v = NodeView::parse(**page, leaves[i]);
            if (!v) {
                continue;
            }
            const PageId expectNext = i + 1 < leaves.size() ? leaves[i + 1] : kNullPage;
            const PageId expectPrev = i > 0 ? leaves[i - 1] : kNullPage;
            if (v->link1() != expectNext || v->link2() != expectPrev) {
                issue(ErrorCode::Corrupted, leaves[i], "leaf sibling links do not match the tree order");
            }
        }
        return {};
    }
};

} // namespace

Result<BTree::TreeStats> BTree::verify(PageContext& ctx, const TreeHandle& tree, VerifyContext& vc) {
    Verifier ver{ctx, vc, tree.owner, {}, {}, std::nullopt, false};
    if (auto s = ver.visit(tree.root, 0, std::nullopt, std::nullopt); !s) {
        return std::unexpected(s.error());
    }
    if (auto s = ver.checkLeafChain(); !s) {
        return std::unexpected(s.error());
    }
    if (ver.stats.height == 0 && ver.stats.leafPages > 0) {
        ver.stats.height = 1;
    }
    return ver.stats;
}

Result<BTree::TreeStats> BTree::statistics(PageContext& ctx, const TreeHandle& tree) {
    std::vector<IntegrityIssue> sink;
    VerifyContext vc;
    vc.issues = &sink;
    vc.maxIssues = ~u64{0};
    vc.readValues = false;
    return verify(ctx, tree, vc);
}

} // namespace datoryta::detail
