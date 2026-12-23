#pragma once
// 실행 중인 라이브러리의 버전 · 빌드 기능 (헤더 버전과 다를 수 있다 — 공유 라이브러리).

#include <string_view>

#include <datoryta/core/Types.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

struct VersionInfo {
    u32 major = 0;
    u32 minor = 0;
    u32 patch = 0;
    std::string_view string;          // "0.1.0"
    std::string_view gitCommit;
    u32 cAbiVersion = 0;
    u32 fileFormatVersion = 0;        // 이 라이브러리가 쓰는 데이터베이스 파일 포맷 버전
    bool compression = false;         // 값 압축 (Compressoryta)
    bool archive = false;             // 백업 패키지 (Archivoryta)
    std::string_view axiontelaVersion;
    std::string_view compressorytaVersion;
};

[[nodiscard]] DATORYTA_API VersionInfo versionInfo() noexcept;

} // namespace datoryta
