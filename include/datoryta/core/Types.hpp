#pragma once
// 기본 정수 · 바이트 타입. 크기 · 오프셋 · 개수는 모두 64 비트 (u64) 다.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <datoryta/core/Export.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using usize = std::size_t;

using ByteSpan = std::span<std::byte>;
using ConstByteSpan = std::span<const std::byte>;

inline constexpr u64 kKiB = 1024;
inline constexpr u64 kMiB = 1024 * kKiB;
inline constexpr u64 kGiB = 1024 * kMiB;
inline constexpr u64 kTiB = 1024 * kGiB;
inline constexpr u64 kUnlimited = std::numeric_limits<u64>::max();

// 키 · 값 입력용 바이트 뷰 (소유하지 않는다). 문자열 · 바이트 span · 벡터 어느 것이든 받는다.
// 키와 값은 임의의 바이트열이다 — UTF-8 일 필요가 없고 NUL 을 담아도 된다.
//
//   users.put(tx, "user_0001", "Player");
//   users.put(tx, datoryta::encodeU64Key(42), std::span<const std::byte>(blob));
class BytesView {
public:
    constexpr BytesView() noexcept = default;
    constexpr BytesView(const char* text) noexcept : BytesView(std::string_view(text)) {}
    constexpr BytesView(std::string_view text) noexcept : data_(text.data()), size_(text.size()) {}
    BytesView(const std::string& text) noexcept : data_(text.data()), size_(text.size()) {}
    BytesView(std::span<const std::byte> bytes) noexcept
        : data_(reinterpret_cast<const char*>(bytes.data())), size_(bytes.size()) {}
    BytesView(std::span<const u8> bytes) noexcept
        : data_(reinterpret_cast<const char*>(bytes.data())), size_(bytes.size()) {}
    BytesView(const std::vector<std::byte>& bytes) noexcept : BytesView(std::span<const std::byte>(bytes)) {}
    BytesView(const std::vector<u8>& bytes) noexcept : BytesView(std::span<const u8>(bytes)) {}
    constexpr BytesView(const void* data, usize size) noexcept : data_(static_cast<const char*>(data)), size_(size) {}

    [[nodiscard]] constexpr const char* data() const noexcept { return data_; }
    [[nodiscard]] constexpr usize size() const noexcept { return size_; }
    [[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] constexpr std::string_view str() const noexcept { return {data_, size_}; }
    [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
        return {reinterpret_cast<const std::byte*>(data_), size_};
    }
    [[nodiscard]] std::string toString() const { return std::string(data_, size_); }

private:
    const char* data_ = nullptr;
    usize size_ = 0;
};

} // namespace datoryta
