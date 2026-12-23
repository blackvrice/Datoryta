#pragma once
// 트랜잭션. docs/Transactions.md · docs/Concurrency.md
//
//   auto tx = db->beginWrite();
//   if (!tx) return 1;
//   if (auto s = users->put(*tx, "user_0001", "Player"); !s) return 1;   // 실패하면 tx 는 소멸 때 rollback
//   if (auto c = tx->commit(); !c) return 1;
//
// 모델 (0.1.0): Single Writer + Multiple Readers.
// - 쓰기 트랜잭션은 한 번에 하나 (프로세스 안 · 프로세스 사이 모두). 바꾼 페이지는 트랜잭션 전용 사본에 모았다가 commit 에서
//   WAL 에 기록 · 동기화한 뒤 공개한다. rollback 은 사본을 버린다 (데이터 파일 · WAL 에 아무것도 남지 않는다).
// - 읽기 트랜잭션은 시작 시점의 커밋된 상태를 끝까지 본다 (Repeatable Read). 그 동안 쓰기 트랜잭션은 진행할 수 있지만
//   commit 은 진행 중인 읽기 트랜잭션이 모두 끝날 때까지 (lockTimeout 까지) 기다린다 — 시간이 지나면 Busy.
// - 쓰기 트랜잭션 안의 읽기는 자기 변경을 본다.
// - 연산이 실패하면 (한도 초과 · IO 오류 · 손상) 트랜잭션은 Failed 상태가 된다: 이후 연산 · commit 은 TransactionFailed,
//   rollback 만 할 수 있다 (부분 변경을 커밋하지 않는다).
// - RAII: 커밋하지 않은 WriteTransaction 이 소멸하면 rollback, ReadTransaction 이 소멸하면 end.
// 스레드 안전: 트랜잭션 객체 하나를 여러 스레드가 동시에 쓰지 않는다 (다른 스레드로 넘기는 것은 된다).
// 같은 스레드에서 읽기 트랜잭션을 연 채로 쓰기 트랜잭션을 commit 하면 자기 자신을 기다려 Busy 로 끝난다.

#include <memory>

#include <datoryta/core/Error.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace detail {
struct TxState;
}

class DATORYTA_API Transaction {
public:
    Transaction() noexcept;
    Transaction(Transaction&&) noexcept;
    Transaction& operator=(Transaction&&) noexcept;
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    // 쓰기 트랜잭션: 커밋하면 이 ID 가 된다. 읽기 트랜잭션: 보고 있는 마지막 커밋의 ID
    [[nodiscard]] u64 id() const noexcept;
    [[nodiscard]] bool isActive() const noexcept;
    [[nodiscard]] bool isWrite() const noexcept;
    // 연산 오류로 실패 상태인가 (쓰기 트랜잭션)
    [[nodiscard]] bool isFailed() const noexcept;

    // 내부용
    [[nodiscard]] const std::shared_ptr<detail::TxState>& state() const noexcept { return state_; }

protected:
    explicit Transaction(std::shared_ptr<detail::TxState> state) noexcept;
    ~Transaction();
    std::shared_ptr<detail::TxState> state_;
};

class DATORYTA_API ReadTransaction final : public Transaction {
public:
    ReadTransaction() noexcept = default;
    ReadTransaction(ReadTransaction&&) noexcept = default;
    ReadTransaction& operator=(ReadTransaction&&) noexcept;
    ~ReadTransaction();
    // 끝낸다 (여러 번 불러도 된다). 이 트랜잭션의 커서는 InvalidState 가 된다
    void end() noexcept;

    explicit ReadTransaction(std::shared_ptr<detail::TxState> state) noexcept : Transaction(std::move(state)) {}
};

class DATORYTA_API WriteTransaction final : public Transaction {
public:
    WriteTransaction() noexcept = default;
    WriteTransaction(WriteTransaction&&) noexcept = default;
    WriteTransaction& operator=(WriteTransaction&&) noexcept;
    ~WriteTransaction(); // 커밋하지 않았으면 rollback

    // 원자적으로 커밋한다. 성공이면 Durability 에 맞게 영속화됐다. 실패하면 트랜잭션은 끝나고 변경은 반영되지 않는다 —
    // 단, WAL 쓰기 · 동기화 실패 (IoError · DiskFull) 는 결과를 확정할 수 없으므로 데이터베이스가 실패 상태가 되어
    // 이후 쓰기를 거부한다 (다시 열면 복구가 결정한다 — docs/Recovery.md).
    [[nodiscard]] Status commit();
    // 버린다 (여러 번 불러도 된다)
    void rollback() noexcept;

    explicit WriteTransaction(std::shared_ptr<detail::TxState> state) noexcept : Transaction(std::move(state)) {}
};

} // namespace datoryta
