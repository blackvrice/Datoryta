// 공개 트랜잭션 객체 — detail::TxState 를 감싼다. docs/Transactions.md

#include <datoryta/database/Transaction.hpp>

#include "core/Internal.hpp"
#include "engine/Engine.hpp"

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

Transaction::Transaction() noexcept = default;
Transaction::Transaction(std::shared_ptr<detail::TxState> state) noexcept : state_(std::move(state)) {}
Transaction::Transaction(Transaction&&) noexcept = default;
Transaction& Transaction::operator=(Transaction&&) noexcept = default;
Transaction::~Transaction() = default;

u64 Transaction::id() const noexcept { return state_ ? state_->id : 0; }
bool Transaction::isActive() const noexcept { return state_ && state_->active; }
bool Transaction::isWrite() const noexcept { return state_ && state_->write; }
bool Transaction::isFailed() const noexcept { return state_ && state_->failed; }

// ---- ReadTransaction ----

ReadTransaction& ReadTransaction::operator=(ReadTransaction&& other) noexcept {
    if (this != &other) {
        end();
        state_ = std::move(other.state_);
    }
    return *this;
}

ReadTransaction::~ReadTransaction() { end(); }

void ReadTransaction::end() noexcept {
    if (state_ && state_->active && state_->engine) {
        state_->engine->endRead(*state_);
    }
}

// ---- WriteTransaction ----

WriteTransaction& WriteTransaction::operator=(WriteTransaction&& other) noexcept {
    if (this != &other) {
        rollback();
        state_ = std::move(other.state_);
    }
    return *this;
}

WriteTransaction::~WriteTransaction() { rollback(); }

Status WriteTransaction::commit() {
    if (!state_ || !state_->engine) {
        return makeError(ErrorCode::InvalidState, "transaction is empty");
    }
    return detail::guarded([&]() -> Status { return state_->engine->commit(*state_); });
}

void WriteTransaction::rollback() noexcept {
    if (state_ && state_->active && state_->engine) {
        state_->engine->rollback(*state_);
    }
}

} // namespace datoryta
