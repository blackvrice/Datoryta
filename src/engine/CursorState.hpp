#pragma once
// 커서 · 스캔 공용 내부. docs/QueryEngine.md

#include <datoryta/database/Collection.hpp>

#include "engine/Engine.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

// pos 의 값 (Overflow · 압축 해제 포함) 을 out 에
[[nodiscard]] Status readValueAt(PageContext& ctx, const LeafPosition& pos, u64 owner, std::string& out);

struct CursorState {
    std::shared_ptr<TxState> tx;
    u64 collection = 0;
    bool valid = false;
    std::string key;
    std::string value;
    bool valueLoaded = false;
    std::optional<LeafPosition> pos;
    u64 modifications = 0; // pos 를 얻은 때의 tx->modifications

    [[nodiscard]] Status check() const;
    [[nodiscard]] Result<TreeHandle> tree();
    // 위치 결과를 상태에 반영한다 (키 복사)
    [[nodiscard]] Status land(std::optional<LeafPosition> p);
};

} // namespace datoryta::detail
