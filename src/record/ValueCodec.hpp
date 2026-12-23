#pragma once
// 값 저장 형식 (Record 모듈). docs/RecordFormat.md · docs/Compression.md
//
// 리프 셀의 flags:
//   bit0 Overflow   — 값은 Overflow Page 사슬에 있다 (셀에는 첫 페이지 ID)
//   bit1 Compressed — 저장된 바이트 = 압축 헤더 8 바이트 + 압축 데이터
// 압축 헤더: u8 algorithm (1 = LZ4 Frame, 2 = Zstandard) · u8 reserved · u16 reserved · u32 originalSize

#include <string>

#include <datoryta/core/Limits.hpp>
#include <datoryta/database/Options.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE::detail {

inline constexpr u8 kCellOverflow = 0x01;
inline constexpr u8 kCellCompressed = 0x02;
inline constexpr u8 kCellKnownFlags = kCellOverflow | kCellCompressed;
inline constexpr u32 kCompressionHeaderSize = 8;

struct EncodedValue {
    std::string bytes; // 저장할 바이트 (압축했으면 헤더 포함)
    bool compressed = false;
};

// 압축이 이득이면 압축한다 (결과가 원본의 7/8 보다 작을 때)
[[nodiscard]] Result<EncodedValue> encodeValue(std::string_view raw, const CollectionOptions& options);
// stored → 원본. compressed 가 아니면 그대로 복사
[[nodiscard]] Status decodeValue(std::string_view stored, bool compressed, const DatabaseLimits& limits,
                                 std::string& out);

} // namespace datoryta::detail
