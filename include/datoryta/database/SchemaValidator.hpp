#pragma once
// SchemaValidator — 컬렉션 레코드(키 · 값) 스키마 검증기 (v0.2.0).
//
// - 키 접두사/길이, 값 크기, UTF-8 유효성 및 사용자 정의 술어 규칙을 검증한다.

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <datoryta/database/Collection.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

struct RecordRule {
    std::string name;
    std::function<bool(std::string_view key, std::string_view value)> predicate;
};

class DATORYTA_API SchemaValidator {
public:
    SchemaValidator& requireKeyPrefix(std::string prefix);
    SchemaValidator& keyLengthRange(usize minBytes, usize maxBytes);
    SchemaValidator& valueLengthRange(usize minBytes, usize maxBytes);
    SchemaValidator& requireUtf8Value(bool enable = true);
    SchemaValidator& addRule(std::string ruleName,
                             std::function<bool(std::string_view key, std::string_view value)> predicate);

    // 단일 (key, value) 쌍 검증
    [[nodiscard]] Status validate(std::string_view key, std::string_view value) const;

    // 검증 통과 시에만 컬렉션에 기록
    [[nodiscard]] Status validatedPut(Collection& col, WriteTransaction& tx,
                                      std::string_view key, std::string_view value) const;

    // 컬렉션 전체 레코드 검증 (통과한 레코드 수 반환, 첫 위반 시 실패)
    [[nodiscard]] Result<u64> validateCollection(const Collection& col) const;

private:
    std::optional<std::string> requiredKeyPrefix_;
    usize minKeyBytes_ = 1u;
    usize maxKeyBytes_ = 0u; // 0 = 무제한
    usize minValueBytes_ = 0u;
    usize maxValueBytes_ = 0u; // 0 = 무제한
    bool requireUtf8Value_ = false;
    std::vector<RecordRule> rules_;
};

} // namespace datoryta
