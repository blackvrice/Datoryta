// SecondaryIndex 구현 — 전용 B+ Tree 컬렉션을 통한 영속 보조 인덱스 (v0.2.0).

#include <datoryta/database/SecondaryIndex.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

SecondaryIndex::SecondaryIndex(Collection base, Collection indexCol, std::string indexName, std::string backingName,
                               IndexKeyExtractor extractor)
    : base_(std::move(base)), indexCol_(std::move(indexCol)), indexName_(std::move(indexName)),
      backingName_(std::move(backingName)), extractor_(std::move(extractor)) {}

std::string SecondaryIndex::makeCompositeKey(std::string_view secondaryKey, std::string_view primaryKey) {
    std::string out;
    out.reserve(secondaryKey.size() + 1u + primaryKey.size());
    out.append(secondaryKey);
    out.push_back('\0');
    out.append(primaryKey);
    return out;
}

std::string SecondaryIndex::makePrefix(std::string_view secondaryKey) {
    std::string out;
    out.reserve(secondaryKey.size() + 1u);
    out.append(secondaryKey);
    out.push_back('\0');
    return out;
}

Result<SecondaryIndex> SecondaryIndex::openOrCreate(Database& db, Collection baseCollection,
                                                    std::string indexName, IndexKeyExtractor extractor) {
    if (!baseCollection.isValid() || indexName.empty() || !extractor) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "SecondaryIndex: invalid collection, name, or extractor"});
    }
    const std::string backingName = "__idx_" + baseCollection.name() + "_" + indexName;
    auto idxCol = db.openOrCreateCollection(backingName);
    if (!idxCol) return std::unexpected(idxCol.error());
    return SecondaryIndex(std::move(baseCollection), std::move(*idxCol), std::move(indexName), backingName,
                          std::move(extractor));
}

Status SecondaryIndex::rebuild(WriteTransaction& tx) {
    if (auto c = indexCol_.clear(tx); !c) return c;
    auto all = base_.scan(tx);
    if (!all) return std::unexpected(all.error());
    for (const auto& rec : *all) {
        if (auto secKey = extractor_(rec.key, rec.value)) {
            const std::string comp = makeCompositeKey(*secKey, rec.key);
            if (auto p = indexCol_.put(tx, comp, ""); !p) return p;
        }
    }
    return {};
}

Status SecondaryIndex::putIndexed(WriteTransaction& tx, std::string_view primaryKey, std::string_view value) {
    // 기존 값이 있었다면 이전 보조 인덱스 엔트리를 제거
    auto prev = base_.find(tx, primaryKey);
    if (!prev) return std::unexpected(prev.error());
    if (*prev) {
        if (auto oldSec = extractor_(primaryKey, **prev)) {
            const std::string oldComp = makeCompositeKey(*oldSec, primaryKey);
            auto er = indexCol_.erase(tx, oldComp);
            if (!er) return std::unexpected(er.error());
        }
    }

    if (auto p = base_.put(tx, primaryKey, value); !p) return p;
    if (auto newSec = extractor_(primaryKey, value)) {
        const std::string newComp = makeCompositeKey(*newSec, primaryKey);
        if (auto p = indexCol_.put(tx, newComp, ""); !p) return p;
    }
    return {};
}

Result<bool> SecondaryIndex::removeIndexed(WriteTransaction& tx, std::string_view primaryKey) {
    auto prev = base_.find(tx, primaryKey);
    if (!prev) return std::unexpected(prev.error());
    if (!*prev) return false;

    if (auto oldSec = extractor_(primaryKey, **prev)) {
        const std::string oldComp = makeCompositeKey(*oldSec, primaryKey);
        auto er = indexCol_.erase(tx, oldComp);
        if (!er) return std::unexpected(er.error());
    }
    return base_.erase(tx, primaryKey);
}

Result<std::vector<std::string>> SecondaryIndex::findPrimaryKeys(std::string_view secondaryKey, u64 limit) const {
    const std::string prefix = makePrefix(secondaryKey);
    auto rows = indexCol_.scanPrefix(prefix, limit);
    if (!rows) return std::unexpected(rows.error());

    std::vector<std::string> keys;
    keys.reserve(rows->size());
    for (const auto& r : *rows) {
        if (r.key.size() > prefix.size()) {
            keys.push_back(r.key.substr(prefix.size()));
        }
    }
    return keys;
}

Result<std::vector<Record>> SecondaryIndex::findRecords(std::string_view secondaryKey, u64 limit) const {
    auto pks = findPrimaryKeys(secondaryKey, limit);
    if (!pks) return std::unexpected(pks.error());

    std::vector<Record> out;
    out.reserve(pks->size());
    for (const auto& pk : *pks) {
        auto val = base_.find(pk);
        if (!val) return std::unexpected(val.error());
        if (*val) {
            out.push_back(Record{pk, std::move(**val)});
        }
    }
    return out;
}

} // namespace datoryta
