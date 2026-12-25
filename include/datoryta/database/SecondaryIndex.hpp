#pragma once
// SecondaryIndex — B+ Tree 컬렉션 기반 영속 보조 인덱스 (v0.2.0).
//
// - 전용 인덱스 컬렉션("__idx_<collection>_<name>")에 "<secondaryKey>\0<primaryKey>" 복합 키를 저장한다.
// - WriteTransaction 안에서 기본 컬렉션과 보조 인덱스를 원자적으로 갱신한다.

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <datoryta/database/Collection.hpp>
#include <datoryta/database/Database.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

using IndexKeyExtractor = std::function<std::optional<std::string>(std::string_view primaryKey, std::string_view value)>;

class DATORYTA_API SecondaryIndex {
public:
    [[nodiscard]] static Result<SecondaryIndex> openOrCreate(Database& db, Collection baseCollection,
                                                             std::string indexName, IndexKeyExtractor extractor);

    [[nodiscard]] const std::string& name() const noexcept { return indexName_; }
    [[nodiscard]] const std::string& backingCollectionName() const noexcept { return backingName_; }

    // 기존 기본 컬렉션의 모든 레코드로 보조 인덱스를 재구축한다.
    [[nodiscard]] Status rebuild(WriteTransaction& tx);

    // 기본 컬렉션과 보조 인덱스를 동일 트랜잭션 안에서 원자적으로 put 한다.
    [[nodiscard]] Status putIndexed(WriteTransaction& tx, std::string_view primaryKey, std::string_view value);

    // 기본 컬렉션과 보조 인덱스를 동일 트랜잭션 안에서 원자적으로 remove 한다.
    [[nodiscard]] Result<bool> removeIndexed(WriteTransaction& tx, std::string_view primaryKey);

    // 보조 키와 일치하는 기본 키 목록을 O(log n) 접두사 스캔으로 조회한다.
    [[nodiscard]] Result<std::vector<std::string>> findPrimaryKeys(std::string_view secondaryKey, u64 limit = 0) const;

    // 보조 키와 일치하는 전체 레코드(key, value)를 조회한다.
    [[nodiscard]] Result<std::vector<Record>> findRecords(std::string_view secondaryKey, u64 limit = 0) const;

private:
    SecondaryIndex(Collection base, Collection indexCol, std::string indexName, std::string backingName,
                   IndexKeyExtractor extractor);

    static std::string makeCompositeKey(std::string_view secondaryKey, std::string_view primaryKey);
    static std::string makePrefix(std::string_view secondaryKey);

    Collection base_;
    Collection indexCol_;
    std::string indexName_;
    std::string backingName_;
    IndexKeyExtractor extractor_;
};

} // namespace datoryta
