#pragma once
// B+ Tree — 컬렉션 · 카탈로그의 Primary Index. docs/IndexEngine.md · docs/RecordFormat.md
//
// 노드 페이지 (Leaf · Internal), 공통 페이지 헤더 24 바이트 뒤:
//   24 u16 cellCount · 26 u16 reserved · 28 u32 reserved
//   32 u64 link1  (Leaf: 다음 리프, Internal: 가장 왼쪽 자식)
//   40 u64 link2  (Leaf: 이전 리프, Internal: 0)
//   48 u64 owner  (컬렉션 ID, 카탈로그 = 0)
//   56 u16 slot[cellCount] (셀 오프셋, 키 순서) · 셀 내용은 페이지 끝에서부터
// Leaf 셀:     u16 keyLength · u8 flags · u8 reserved · u32 storedValueLength · key · (inline 값 | u64 overflow 첫 페이지)
// Internal 셀: u16 keyLength · u64 child · key       (keys[i] ≤ child(i+1) 의 모든 키, child(i) 의 키 < keys[i])
//
// 쓰기는 노드를 디코드 → 수정 → 다시 인코드한다 (조각 모음이 필요 없다). 읽기는 페이지 바이트에서 바로 이진 탐색한다.
// 불변 조건: 키 엄격 오름차순 · 모든 리프 같은 깊이 · 리프 형제 연결이 키 순서 · 루트가 아닌 리프는 비어 있지 않다.
// 삭제: 빈 노드는 부모에서 떼어 내고, 1/4 미만으로 찬 노드는 형제와 합쳐서 한 페이지에 들어가면 합친다 (재분배는 하지 않는다).

#include <optional>
#include <string>
#include <vector>

#include <datoryta/core/Limits.hpp>
#include <datoryta/database/Options.hpp>
#include <datoryta/maintenance/Integrity.hpp>

#include "page/PageFormat.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

// 트리가 페이지를 읽고 쓰는 통로 (읽기 트랜잭션 · 쓰기 트랜잭션 · 검증)
class PageContext {
public:
    virtual ~PageContext() = default;
    [[nodiscard]] virtual u32 pageSize() const noexcept = 0;
    [[nodiscard]] virtual const DatabaseLimits& limits() const noexcept = 0;
    [[nodiscard]] virtual u64 pageCount() const noexcept = 0;
    // 검증된 페이지 (범위 밖 ID 는 Corrupted)
    [[nodiscard]] virtual Result<PageRef> read(PageId id) = 0;
    // 트랜잭션 전용 사본 (쓰기 트랜잭션만)
    [[nodiscard]] virtual Result<PageBuf*> mutate(PageId id) = 0;
    // 새 페이지 (Free List 또는 파일 끝). 버퍼는 initPage 된 상태
    [[nodiscard]] virtual Result<PageId> allocate(PageType type) = 0;
    [[nodiscard]] virtual Status release(PageId id) = 0;
};

inline constexpr u32 kNodeHeaderSize = 56;
inline constexpr u32 kLeafCellHeader = 8;
inline constexpr u32 kInternalCellHeader = 10;

[[nodiscard]] inline u32 maxCellSize(u32 pageSize) noexcept { return (pageSize - kNodeHeaderSize) / 4 - 2; }

// 검증된 읽기 전용 노드 뷰 (페이지 바이트를 빌린다)
class NodeView {
public:
    [[nodiscard]] static Result<NodeView> parse(ConstByteSpan page, PageId id);

    [[nodiscard]] bool isLeaf() const noexcept { return leaf_; }
    [[nodiscard]] usize count() const noexcept { return count_; }
    [[nodiscard]] PageId link1() const noexcept { return link1_; }
    [[nodiscard]] PageId link2() const noexcept { return link2_; }
    [[nodiscard]] u64 owner() const noexcept { return owner_; }
    [[nodiscard]] PageId id() const noexcept { return id_; }
    [[nodiscard]] std::string_view key(usize i) const noexcept;
    // Leaf
    [[nodiscard]] u8 flags(usize i) const noexcept;
    [[nodiscard]] u32 storedSize(usize i) const noexcept;
    [[nodiscard]] std::string_view inlineValue(usize i) const noexcept; // Overflow 가 아닐 때
    [[nodiscard]] PageId overflowPage(usize i) const noexcept;         // Overflow 일 때
    // Internal: i ∈ [0, count]
    [[nodiscard]] PageId child(usize i) const noexcept;
    // key(i) >= k 인 첫 i / key(i) > k 인 첫 i
    [[nodiscard]] usize lowerBound(std::string_view k) const noexcept;
    [[nodiscard]] usize upperBound(std::string_view k) const noexcept;
    [[nodiscard]] usize usedBytes() const noexcept { return used_; }

private:
    [[nodiscard]] const std::byte* cell(usize i) const noexcept;
    ConstByteSpan page_;
    PageId id_ = 0;
    bool leaf_ = false;
    usize count_ = 0;
    PageId link1_ = 0, link2_ = 0;
    u64 owner_ = 0;
    usize used_ = 0;
};

struct TreeHandle {
    PageId root = kNullPage;
    u64 owner = 0;
};

// 찾은 값 (page 가 살아 있는 동안 inlineValue 가 유효)
struct FoundValue {
    PageRef page;
    u8 flags = 0;
    u32 storedSize = 0;
    std::string_view inlineValue;
    PageId overflow = kNullPage;
};

// 리프 위치 (커서)
struct LeafPosition {
    PageRef page;
    PageId id = kNullPage;
    usize index = 0;
};

enum class PutOutcome { Inserted, Replaced };

class BTree {
public:
    [[nodiscard]] static Result<PageId> create(PageContext& ctx, u64 owner);
    [[nodiscard]] static Result<std::optional<FoundValue>> find(PageContext& ctx, const TreeHandle& tree,
                                                                std::string_view key);
    // stored: 저장 형식 값 (ValueCodec). handle.root 가 바뀔 수 있다
    [[nodiscard]] static Result<PutOutcome> put(PageContext& ctx, TreeHandle& tree, std::string_view key,
                                                std::string_view stored, bool compressed, PutMode mode);
    [[nodiscard]] static Result<bool> erase(PageContext& ctx, TreeHandle& tree, std::string_view key);
    // 모든 페이지를 Free List 로 (handle.root 는 무효가 된다)
    [[nodiscard]] static Status destroy(PageContext& ctx, const TreeHandle& tree);
    // 저장된 값 바이트 (Overflow 사슬 포함)
    [[nodiscard]] static Status readStored(PageContext& ctx, const FoundValue& value, u64 owner, std::string& out);

    // ---- 커서 ----
    // key 이상인 첫 위치 / key 이하인 마지막 위치 / 처음 / 끝. 없으면 nullopt
    [[nodiscard]] static Result<std::optional<LeafPosition>> seekGE(PageContext& ctx, const TreeHandle& tree,
                                                                    std::string_view key);
    [[nodiscard]] static Result<std::optional<LeafPosition>> seekLE(PageContext& ctx, const TreeHandle& tree,
                                                                    std::string_view key);
    [[nodiscard]] static Result<std::optional<LeafPosition>> first(PageContext& ctx, const TreeHandle& tree);
    [[nodiscard]] static Result<std::optional<LeafPosition>> last(PageContext& ctx, const TreeHandle& tree);
    // 다음 · 이전 항목 (형제 연결). 끝이면 false (pos 는 그대로)
    [[nodiscard]] static Result<bool> next(PageContext& ctx, LeafPosition& pos, u64 owner);
    [[nodiscard]] static Result<bool> prev(PageContext& ctx, LeafPosition& pos, u64 owner);
    [[nodiscard]] static Result<NodeView> view(const LeafPosition& pos);

    // ---- 검증 · 통계 ----
    struct VerifyContext {
        std::vector<IntegrityIssue>* issues = nullptr;
        std::vector<u8>* pageOwnerMap = nullptr; // 페이지 회계 (0 = 미사용, 1 = 사용) — nullptr 이면 하지 않는다
        u64 maxIssues = 100;
        bool readValues = true;
        std::string collection;
    };
    struct TreeStats {
        u64 records = 0;
        u32 height = 0;
        u64 leafPages = 0;
        u64 internalPages = 0;
        u64 overflowPages = 0;
        u64 keyBytes = 0;
        u64 storedBytes = 0;
    };
    // 불변 조건 검사. 문제는 issues 에 쌓고, 계속할 수 없는 오류 (IO) 만 Result 오류로
    [[nodiscard]] static Result<TreeStats> verify(PageContext& ctx, const TreeHandle& tree, VerifyContext& vc);
    // 통계만 (검증 없이 순회)
    [[nodiscard]] static Result<TreeStats> statistics(PageContext& ctx, const TreeHandle& tree);
};

// Overflow 사슬의 페이지 수
[[nodiscard]] inline u64 overflowPageCount(u64 storedSize, u32 pageSize) noexcept {
    const u64 cap = overflowCapacity(pageSize);
    return (storedSize + cap - 1) / cap;
}

} // namespace datoryta::detail
