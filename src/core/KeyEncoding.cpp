#include <datoryta/core/KeyEncoding.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace {
std::string bigEndian(u64 v) {
    std::string s(8, '\0');
    for (int i = 0; i < 8; ++i) {
        s[static_cast<usize>(i)] = static_cast<char>((v >> (56 - 8 * i)) & 0xFF);
    }
    return s;
}
Result<u64> fromBigEndian(std::string_view key) {
    if (key.size() != 8) {
        return makeError(ErrorCode::InvalidArgument, "encoded numeric key must be 8 bytes");
    }
    u64 v = 0;
    for (char c : key) {
        v = (v << 8) | static_cast<u8>(c);
    }
    return v;
}
constexpr u64 kSign = u64{1} << 63;
} // namespace

std::string encodeU64Key(u64 value) { return bigEndian(value); }

std::string encodeI64Key(i64 value) { return bigEndian(static_cast<u64>(value) ^ kSign); }

Result<std::string> encodeF64Key(double value) {
    if (std::isnan(value)) {
        return makeError(ErrorCode::InvalidArgument, "NaN cannot be used as a key");
    }
    if (value == 0.0) {
        value = 0.0; // -0.0 → +0.0
    }
    u64 bits = std::bit_cast<u64>(value);
    // 양수: 부호 비트를 켠다. 음수: 모든 비트를 뒤집는다 → 부호 없는 순서가 숫자 순서
    bits = (bits & kSign) ? ~bits : (bits | kSign);
    return bigEndian(bits);
}

Result<u64> decodeU64Key(std::string_view key) { return fromBigEndian(key); }

Result<i64> decodeI64Key(std::string_view key) {
    auto v = fromBigEndian(key);
    if (!v) {
        return std::unexpected(v.error());
    }
    return static_cast<i64>(*v ^ kSign);
}

Result<double> decodeF64Key(std::string_view key) {
    auto v = fromBigEndian(key);
    if (!v) {
        return std::unexpected(v.error());
    }
    u64 bits = *v;
    bits = (bits & kSign) ? (bits & ~kSign) : ~bits;
    const double d = std::bit_cast<double>(bits);
    if (std::isnan(d)) {
        return makeError(ErrorCode::InvalidArgument, "encoded key decodes to NaN");
    }
    return d;
}

int compareKeys(std::string_view a, std::string_view b) noexcept {
    const usize n = std::min(a.size(), b.size());
    if (n != 0) {
        const int c = std::memcmp(a.data(), b.data(), n);
        if (c != 0) {
            return c < 0 ? -1 : 1;
        }
    }
    if (a.size() == b.size()) {
        return 0;
    }
    return a.size() < b.size() ? -1 : 1;
}

std::string prefixSuccessor(std::string_view prefix) {
    std::string s(prefix);
    while (!s.empty()) {
        auto& last = reinterpret_cast<unsigned char&>(s.back());
        if (last != 0xFF) {
            ++last;
            return s;
        }
        s.pop_back();
    }
    return s; // 끝 없음
}

} // namespace datoryta
