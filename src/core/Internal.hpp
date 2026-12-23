#pragma once
// 내부 공용 도구: 고정 폭 리틀 엔디언 인코딩 · 넘침 검사 · CRC-32C · 예외 경계. 설치하지 않는다.

#include <bit>
#include <cstring>
#include <exception>
#include <new>
#include <string>
#include <string_view>

#include <datoryta/core/Error.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

// ---- 리틀 엔디언 고정 폭 (파일 포맷은 플랫폼 · 컴파일러 메모리 배치를 쓰지 않는다) ----
inline void storeU16(std::byte* p, u16 v) noexcept {
    p[0] = static_cast<std::byte>(v & 0xFF);
    p[1] = static_cast<std::byte>(v >> 8);
}
inline void storeU32(std::byte* p, u32 v) noexcept {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
    }
}
inline void storeU64(std::byte* p, u64 v) noexcept {
    for (int i = 0; i < 8; ++i) {
        p[i] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
    }
}
[[nodiscard]] inline u16 loadU16(const std::byte* p) noexcept {
    return static_cast<u16>(static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8));
}
[[nodiscard]] inline u32 loadU32(const std::byte* p) noexcept {
    u32 v = 0;
    for (int i = 3; i >= 0; --i) {
        v = (v << 8) | static_cast<u32>(p[i]);
    }
    return v;
}
[[nodiscard]] inline u64 loadU64(const std::byte* p) noexcept {
    u64 v = 0;
    for (int i = 7; i >= 0; --i) {
        v = (v << 8) | static_cast<u64>(p[i]);
    }
    return v;
}

// ---- 넘침 검사 ----
[[nodiscard]] inline bool addOverflows(u64 a, u64 b, u64& out) noexcept {
    out = a + b;
    return out < a;
}
[[nodiscard]] inline bool mulOverflows(u64 a, u64 b, u64& out) noexcept {
    if (a != 0 && b > ~u64{0} / a) {
        return true;
    }
    out = a * b;
    return false;
}

// ---- 체크섬 (CRC-32C, Compressoryta) ----
// 손상 감지용이다 — 인증 · 서명이 아니다 (docs/Security.md)
[[nodiscard]] u32 crc32c(ConstByteSpan data, u32 seed = 0) noexcept;

// ---- 오류 도우미 ----
[[nodiscard]] inline std::unexpected<Error> corrupted(std::string message, std::string context = {}) {
    return makeError(ErrorCode::Corrupted, std::move(message), std::move(context));
}
[[nodiscard]] inline std::string pageContext(u64 pageId) { return "page " + std::to_string(pageId); }

// 예외를 라이브러리 밖으로 내보내지 않는다 (std::bad_alloc → OutOfMemory)
template <class F>
auto guarded(F&& f) noexcept -> decltype(f()) {
    try {
        return f();
    } catch (const std::bad_alloc&) {
        return makeError(ErrorCode::OutOfMemory, "memory allocation failed");
    } catch (const std::exception& e) {
        return makeError(ErrorCode::InternalError, std::string("unexpected exception: ") + e.what());
    } catch (...) {
        return makeError(ErrorCode::InternalError, "unexpected exception");
    }
}

[[nodiscard]] inline ConstByteSpan asBytes(std::string_view s) noexcept {
    return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}
[[nodiscard]] inline std::string_view asView(ConstByteSpan b) noexcept {
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}

} // namespace datoryta::detail
