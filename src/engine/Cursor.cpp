// 양방향 커서. docs/QueryEngine.md
//
// 커서는 현재 키 · 값을 자기 문자열로 복사해 둔다. 쓰기 트랜잭션이 커서를 연 뒤 데이터를 바꾸면 (modifications 가 늘면)
// 잡고 있던 리프 위치는 버리고 다음 이동에서 마지막 키로 다시 찾아간다.

#include "engine/CursorState.hpp"

#include <datoryta/core/KeyEncoding.hpp>

#include "core/Internal.hpp"
#include "record/ValueCodec.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace detail {

Status readValueAt(PageContext& ctx, const LeafPosition& pos, u64 owner, std::string& out) {
    auto v = BTree::view(pos);
    if (!v) {
        return std::unexpected(v.error());
    }
    FoundValue fv;
    fv.page = pos.page;
    fv.flags = v->flags(pos.index);
    fv.storedSize = v->storedSize(pos.index);
    if (fv.flags & kCellOverflow) {
        fv.overflow = v->overflowPage(pos.index);
    } else {
        fv.inlineValue = v->inlineValue(pos.index);
    }
    if (!(fv.flags & kCellCompressed)) {
        return BTree::readStored(ctx, fv, owner, out);
    }
    std::string stored;
    if (auto s = BTree::readStored(ctx, fv, owner, stored); !s) {
        return s;
    }
    return decodeValue(stored, true, ctx.limits(), out);
}

Status CursorState::check() const {
    if (!tx || !tx->engine) {
        return makeError(ErrorCode::InvalidState, "cursor is empty");
    }
    if (auto s = tx->engine->checkTx(*tx, false); !s) {
        return s;
    }
    return {};
}

Result<TreeHandle> CursorState::tree() {
    auto d = tx->engine->collectionById(*tx, collection);
    if (!d) {
        return std::unexpected(d.error());
    }
    return TreeHandle{d->root, d->id};
}

Status CursorState::land(std::optional<LeafPosition> p) {
    valueLoaded = false;
    value.clear();
    modifications = tx->modifications;
    if (!p) {
        valid = false;
        pos.reset();
        key.clear();
        return {};
    }
    auto v = BTree::view(*p);
    if (!v) {
        valid = false;
        return std::unexpected(v.error());
    }
    key.assign(v->key(p->index));
    pos = std::move(p);
    valid = true;
    return {};
}

} // namespace detail

using detail::CursorState;

Cursor::Cursor() noexcept = default;
Cursor::Cursor(std::unique_ptr<detail::CursorState> state) noexcept : state_(std::move(state)) {}
Cursor::Cursor(Cursor&&) noexcept = default;
Cursor& Cursor::operator=(Cursor&&) noexcept = default;
Cursor::~Cursor() = default;

namespace {

enum class Seek { First, Last, GE, LE };

Status seekImpl(CursorState* st, Seek how, std::string_view key) {
    if (!st) {
        return makeError(ErrorCode::InvalidState, "cursor is empty");
    }
    return detail::guarded([&]() -> Status {
        if (auto s = st->check(); !s) {
            return s;
        }
        auto t = st->tree();
        if (!t) {
            st->valid = false;
            return std::unexpected(t.error());
        }
        auto ctx = st->tx->engine->context(*st->tx);
        Result<std::optional<detail::LeafPosition>> r = std::optional<detail::LeafPosition>{};
        switch (how) {
        case Seek::First:
            r = detail::BTree::first(*ctx, *t);
            break;
        case Seek::Last:
            r = detail::BTree::last(*ctx, *t);
            break;
        case Seek::GE:
            r = detail::BTree::seekGE(*ctx, *t, key);
            break;
        case Seek::LE:
            r = detail::BTree::seekLE(*ctx, *t, key);
            break;
        }
        if (!r) {
            st->valid = false;
            return std::unexpected(r.error());
        }
        return st->land(std::move(*r));
    });
}

Status stepImpl(CursorState* st, bool forward) {
    if (!st) {
        return makeError(ErrorCode::InvalidState, "cursor is empty");
    }
    return detail::guarded([&]() -> Status {
        if (auto s = st->check(); !s) {
            return s;
        }
        if (!st->valid) {
            return makeError(ErrorCode::InvalidState, "cursor is not positioned on a record");
        }
        auto t = st->tree();
        if (!t) {
            st->valid = false;
            return std::unexpected(t.error());
        }
        auto ctx = st->tx->engine->context(*st->tx);
        if (st->modifications != st->tx->modifications) {
            // 트랜잭션이 데이터를 바꿨다 — 마지막 키로 다시 찾는다
            const std::string last = st->key;
            auto r = forward ? detail::BTree::seekGE(*ctx, *t, last) : detail::BTree::seekLE(*ctx, *t, last);
            if (!r) {
                st->valid = false;
                return std::unexpected(r.error());
            }
            if (auto s = st->land(std::move(*r)); !s) {
                return s;
            }
            if (!st->valid || st->key != last) {
                return {}; // 지워진 키 — 이미 다음 (이전) 레코드에 있다
            }
        }
        const std::string before = st->key;
        auto moved = forward ? detail::BTree::next(*ctx, *st->pos, t->owner)
                             : detail::BTree::prev(*ctx, *st->pos, t->owner);
        if (!moved) {
            st->valid = false;
            return std::unexpected(moved.error());
        }
        if (!*moved) {
            return st->land(std::nullopt);
        }
        if (auto s = st->land(std::move(st->pos)); !s) {
            return s;
        }
        // 손상된 형제 연결이 순환을 만들지 못하도록 진행 방향의 엄격한 순서를 확인한다
        const int c = compareKeys(st->key, before);
        if ((forward && c <= 0) || (!forward && c >= 0)) {
            st->valid = false;
            return detail::corrupted("leaf chain is out of key order", st->key);
        }
        return {};
    });
}

} // namespace

Status Cursor::seekFirst() { return seekImpl(state_.get(), Seek::First, {}); }
Status Cursor::seekLast() { return seekImpl(state_.get(), Seek::Last, {}); }
Status Cursor::seek(BytesView key) { return seekImpl(state_.get(), Seek::GE, key.str()); }
Status Cursor::seekForPrev(BytesView key) { return seekImpl(state_.get(), Seek::LE, key.str()); }
Status Cursor::next() { return stepImpl(state_.get(), true); }
Status Cursor::prev() { return stepImpl(state_.get(), false); }

bool Cursor::valid() const noexcept { return state_ && state_->valid && state_->tx && state_->tx->active; }

std::string_view Cursor::key() const noexcept { return valid() ? std::string_view(state_->key) : std::string_view{}; }

Result<std::string_view> Cursor::value() {
    if (!state_) {
        return makeError(ErrorCode::InvalidState, "cursor is empty");
    }
    return detail::guarded([&]() -> Result<std::string_view> {
        auto* st = state_.get();
        if (auto s = st->check(); !s) {
            return std::unexpected(s.error());
        }
        if (!st->valid) {
            return makeError(ErrorCode::InvalidState, "cursor is not positioned on a record");
        }
        if (st->valueLoaded) {
            return std::string_view(st->value);
        }
        auto ctx = st->tx->engine->context(*st->tx);
        if (st->modifications != st->tx->modifications) {
            // 위치가 오래됐다 — 키로 다시 찾는다
            auto t = st->tree();
            if (!t) {
                return std::unexpected(t.error());
            }
            auto f = detail::BTree::seekGE(*ctx, *t, st->key);
            if (!f) {
                return std::unexpected(f.error());
            }
            const std::string k = st->key;
            if (auto s = st->land(std::move(*f)); !s) {
                return std::unexpected(s.error());
            }
            if (!st->valid || st->key != k) {
                return makeError(ErrorCode::NotFound, "record was erased by this transaction");
            }
        }
        if (auto s = detail::readValueAt(*ctx, *st->pos, st->collection, st->value); !s) {
            return std::unexpected(s.error());
        }
        st->valueLoaded = true;
        return std::string_view(st->value);
    });
}

} // namespace datoryta
