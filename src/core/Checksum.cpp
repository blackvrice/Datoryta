// CRC-32C — Compressoryta 의 구현을 쓴다 (자체 구현하지 않는다).
#include "core/Internal.hpp"

#include <optional>

#include <compressoryta/checksum/Checksum.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

namespace {
// Compressoryta Checksum 객체는 상태를 가진다 — 스레드마다 하나
struct Crc32cState {
    std::optional<compressoryta::Checksum> checksum;
    Crc32cState() {
        if (auto c = compressoryta::Checksum::create(compressoryta::ChecksumType::Crc32c); c) {
            checksum.emplace(std::move(*c));
        }
    }
};
} // namespace

u32 crc32c(ConstByteSpan data, u32 seed) noexcept {
    thread_local Crc32cState state;
    if (!state.checksum) {
        // 생성 실패는 메모리 부족뿐이다 — 0 을 돌려주면 검증이 실패해 손상으로 보고된다 (거짓 성공은 없다)
        return 0;
    }
    state.checksum->reset();
    if (seed != 0) {
        // seed 를 앞에 섞는다 (WAL 세대 값을 체크섬에 넣는 용도)
        std::byte s[4];
        storeU32(s, seed);
        state.checksum->update(compressoryta::ConstByteSpan(s, 4));
    }
    state.checksum->update(compressoryta::ConstByteSpan(data.data(), data.size()));
    return static_cast<u32>(state.checksum->value());
}

} // namespace datoryta::detail
