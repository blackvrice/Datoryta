// SchemaValidator 구현 — 컬렉션 레코드 스키마 규칙 검증 (v0.2.0).

#include <datoryta/database/SchemaValidator.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

namespace {

// RFC 3629 엄격 UTF-8 유효성 검사
bool isValidUtf8(std::string_view s) noexcept {
    usize i = 0;
    const usize n = s.size();
    while (i < n) {
        const u8 b0 = static_cast<u8>(s[i]);
        if (b0 < 0x80u) {
            ++i;
        } else if ((b0 & 0xE0u) == 0xC0u) {
            if (i + 1 >= n || b0 < 0xC2u) return false;
            const u8 b1 = static_cast<u8>(s[i + 1]);
            if ((b1 & 0xC0u) != 0x80u) return false;
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            if (i + 2 >= n) return false;
            const u8 b1 = static_cast<u8>(s[i + 1]);
            const u8 b2 = static_cast<u8>(s[i + 2]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false;
            if (b0 == 0xEDu && b1 >= 0xA0u) return false; // surrogate
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            if (i + 3 >= n || b0 > 0xF4u) return false;
            const u8 b1 = static_cast<u8>(s[i + 1]);
            const u8 b2 = static_cast<u8>(s[i + 2]);
            const u8 b3 = static_cast<u8>(s[i + 3]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u && b1 < 0x90u) return false;
            if (b0 == 0xF4u && b1 >= 0x90u) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

SchemaValidator& SchemaValidator::requireKeyPrefix(std::string prefix) {
    requiredKeyPrefix_ = std::move(prefix);
    return *this;
}

SchemaValidator& SchemaValidator::keyLengthRange(usize minBytes, usize maxBytes) {
    minKeyBytes_ = minBytes;
    maxKeyBytes_ = maxBytes;
    return *this;
}

SchemaValidator& SchemaValidator::valueLengthRange(usize minBytes, usize maxBytes) {
    minValueBytes_ = minBytes;
    maxValueBytes_ = maxBytes;
    return *this;
}

SchemaValidator& SchemaValidator::requireUtf8Value(bool enable) {
    requireUtf8Value_ = enable;
    return *this;
}

SchemaValidator& SchemaValidator::addRule(std::string ruleName,
                                          std::function<bool(std::string_view key, std::string_view value)> predicate) {
    rules_.push_back(RecordRule{std::move(ruleName), std::move(predicate)});
    return *this;
}

Status SchemaValidator::validate(std::string_view key, std::string_view value) const {
    if (key.size() < minKeyBytes_) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "schema: key shorter than minKeyBytes"});
    }
    if (maxKeyBytes_ > 0 && key.size() > maxKeyBytes_) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "schema: key longer than maxKeyBytes"});
    }
    if (requiredKeyPrefix_ && !key.starts_with(*requiredKeyPrefix_)) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "schema: key missing required prefix"});
    }
    if (value.size() < minValueBytes_) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "schema: value shorter than minValueBytes"});
    }
    if (maxValueBytes_ > 0 && value.size() > maxValueBytes_) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "schema: value longer than maxValueBytes"});
    }
    if (requireUtf8Value_ && !isValidUtf8(value)) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "schema: value is not valid UTF-8"});
    }
    for (const auto& rule : rules_) {
        if (rule.predicate && !rule.predicate(key, value)) {
            return std::unexpected(Error{ErrorCode::InvalidArgument, "schema rule failed: " + rule.name});
        }
    }
    return {};
}

Status SchemaValidator::validatedPut(Collection& col, WriteTransaction& tx,
                                     std::string_view key, std::string_view value) const {
    if (auto s = validate(key, value); !s) return s;
    return col.put(tx, key, value);
}

Result<u64> SchemaValidator::validateCollection(const Collection& col) const {
    auto all = col.scan();
    if (!all) return std::unexpected(all.error());
    for (const auto& rec : *all) {
        if (auto s = validate(rec.key, rec.value); !s) {
            return std::unexpected(s.error());
        }
    }
    return static_cast<u64>(all->size());
}

} // namespace datoryta
