#pragma once
// 정렬 가능한 키 인코딩 (Record 모듈). docs/DataTypes.md
//
// Datoryta 키는 부호 없는 바이트 사전식으로 정렬된다. 숫자 키를 그대로 (리틀 엔디언 메모리) 넣으면 숫자 순서가 되지 않으므로
// 아래 인코딩을 쓴다. 인코딩한 키는 같은 타입끼리 숫자 순서와 바이트 순서가 같다.
//   u64   — 8 바이트 빅 엔디언
//   i64   — 부호 비트를 뒤집은 8 바이트 빅 엔디언 (음수 < 0 < 양수)
//   f64   — IEEE 754 비트를 정렬 가능하게 바꾼 8 바이트. NaN 은 거부 (InvalidArgument), -0.0 은 +0.0 으로 정규화,
//           -Inf < 유한 음수 < 0 < 유한 양수 < +Inf
// 복합 키는 고정 길이 부분을 앞에 이어 붙이면 된다 (가변 길이 문자열 부분은 맨 끝에 둔다).

#include <string>
#include <string_view>

#include <datoryta/core/Error.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

[[nodiscard]] DATORYTA_API std::string encodeU64Key(u64 value);
[[nodiscard]] DATORYTA_API std::string encodeI64Key(i64 value);
[[nodiscard]] DATORYTA_API Result<std::string> encodeF64Key(double value);

// 8 바이트가 아니면 InvalidArgument
[[nodiscard]] DATORYTA_API Result<u64> decodeU64Key(std::string_view key);
[[nodiscard]] DATORYTA_API Result<i64> decodeI64Key(std::string_view key);
[[nodiscard]] DATORYTA_API Result<double> decodeF64Key(std::string_view key);

// 키 비교 (엔진과 같은 규칙): 음수 · 0 · 양수
[[nodiscard]] DATORYTA_API int compareKeys(std::string_view a, std::string_view b) noexcept;
// prefix 로 시작하는 모든 키보다 큰 가장 작은 키 (접두사 범위의 끝, 배타). prefix 가 모두 0xFF 거나 비면 nullopt 대신 빈 문자열
[[nodiscard]] DATORYTA_API std::string prefixSuccessor(std::string_view prefix);

} // namespace datoryta
