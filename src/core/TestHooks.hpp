#pragma once
// 장애 시험용 훅 (crash_worker 가 설정한다). 기본값은 비어 있어 비용은 원자적 읽기 한 번이다. 설치하지 않는다.
//   crashPoint("wal.after_sync") — 훅이 있으면 부른다 (훅이 프로세스를 즉시 끝낼 수 있다)
//   tornWriteBytes — 0 보다 크면 다음 WAL 추가 쓰기를 그 바이트만 쓰고 crashPoint("wal.torn_write") 를 부른다

#include <atomic>

#include <datoryta/core/Types.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail::testing {

using CrashHook = void (*)(const char* point);

DATORYTA_API extern std::atomic<CrashHook> g_crashHook;
DATORYTA_API extern std::atomic<i64> g_tornWriteBytes;

inline void crashPoint(const char* point) noexcept {
    if (auto h = g_crashHook.load(std::memory_order_relaxed)) {
        h(point);
    }
}

} // namespace datoryta::detail::testing
