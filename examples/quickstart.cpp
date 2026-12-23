// 빠른 시작: 열기 · 컬렉션 · 트랜잭션 · 조회 · 접두사 검색. docs/GettingStarted.md
#include <cstdio>

#include <datoryta/Datoryta.hpp>

using namespace datoryta;

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "application.daty";
    auto db = Database::open(path, DatabaseOptions{});
    if (!db) {
        std::fprintf(stderr, "open: %s\n", db.error().describe().c_str());
        return 1;
    }
    auto users = db->openOrCreateCollection("users");
    if (!users) {
        std::fprintf(stderr, "collection: %s\n", users.error().describe().c_str());
        return 1;
    }
    auto tx = db->beginWrite();
    if (!tx) {
        return 1;
    }
    if (auto r = users->put(*tx, "user_0001", "Player"); !r) {
        return 1; // tx 는 소멸할 때 rollback 된다
    }
    if (auto r = users->put(*tx, "user_0002", "Second"); !r) {
        return 1;
    }
    if (auto committed = tx->commit(); !committed) {
        std::fprintf(stderr, "commit: %s\n", committed.error().describe().c_str());
        return 1;
    }
    auto value = users->get("user_0001");
    if (!value) {
        return 1;
    }
    std::printf("user_0001 = %s\n", value->c_str());
    auto results = users->scanPrefix("user_");
    if (!results) {
        return 1;
    }
    for (const auto& r : *results) {
        std::printf("%s -> %s\n", r.key.c_str(), r.value.c_str());
    }
    return db->close() ? 0 : 1;
}
