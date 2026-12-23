// 게임 세이브 예: 정수 키 인코딩 · 원자적 배치 · 커서 · 백업. docs/GettingStarted.md
#include <cstdio>
#include <string>
#include <vector>

#include <datoryta/Datoryta.hpp>

using namespace datoryta;

int main(int argc, char** argv) {
    const std::string path = argc > 1 ? argv[1] : "save.daty";
    auto db = Database::open(path);
    if (!db) {
        std::fprintf(stderr, "%s\n", db.error().describe().c_str());
        return 1;
    }
    auto inventory = db->openOrCreateCollection("inventory");
    auto slots = db->openOrCreateCollection("slots");
    if (!inventory || !slots) {
        return 1;
    }
    // 아이템 획득과 슬롯 갱신을 한 트랜잭션으로 — 중간에 프로그램이 죽어도 둘 다 반영되거나 둘 다 안 된다
    {
        auto tx = db->beginWrite();
        if (!tx) {
            return 1;
        }
        std::vector<std::string> keys, values;
        for (u64 id = 1; id <= 5; ++id) {
            keys.push_back(encodeU64Key(id * 100)); // 숫자 순서로 정렬되는 키
            values.push_back("item-" + std::to_string(id));
        }
        std::vector<KeyValue> batch;
        for (size_t i = 0; i < keys.size(); ++i) {
            batch.push_back(KeyValue{keys[i], values[i]});
        }
        if (!inventory->putBatch(*tx, batch) || !slots->put(*tx, "slot_1", encodeU64Key(300))) {
            return 1;
        }
        if (!tx->commit()) {
            return 1;
        }
    }
    // 읽기 트랜잭션 + 커서 (일관된 스냅샷)
    auto rt = db->beginRead();
    if (!rt) {
        return 1;
    }
    auto cur = inventory->cursor(*rt);
    if (!cur) {
        return 1;
    }
    for (auto s = cur->seekFirst(); s && cur->valid(); s = cur->next()) {
        auto v = cur->value();
        std::printf("item %llu: %s\n", static_cast<unsigned long long>(*decodeU64Key(cur->key())),
                    v ? std::string(*v).c_str() : "?");
    }
    rt->end();
    // 일관된 백업
    BackupOptions bo;
    bo.overwrite = true;
    if (auto b = DatabaseBackup::create(*db, path + ".bak", bo); !b) {
        std::fprintf(stderr, "backup: %s\n", b.error().describe().c_str());
        return 1;
    }
    std::printf("backup written to %s.bak\n", path.c_str());
    return 0;
}
