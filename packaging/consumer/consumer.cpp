// 패키지 소비자 (C++): 생성 · 쓰기 · 다시 열기 · 검색 · 검증 · 백업
#include <cstdio>
#include <filesystem>
#include <string>

#include <datoryta/Datoryta.hpp>

using namespace datoryta;
namespace fs = std::filesystem;

#define EXPECT(cond)                                                                                                   \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "consumer_cpp: check failed at line %d: %s\n", __LINE__, #cond);                     \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)

int main(int argc, char** argv) {
    const fs::path dir = argc > 1 ? fs::path(argv[1]) : fs::path("work-cpp");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path path = dir / "consumer.daty";
    const auto vi = versionInfo();
    std::printf("Datoryta %s (file format %u)\n", std::string(vi.string).c_str(), vi.fileFormatVersion);
    {
        auto db = Database::create(path);
        EXPECT(db.has_value());
        auto users = db->openOrCreateCollection("users");
        EXPECT(users.has_value());
        auto tx = db->beginWrite();
        EXPECT(tx.has_value());
        for (int i = 0; i < 1000; ++i) {
            char k[32];
            std::snprintf(k, sizeof k, "user_%04d", i);
            EXPECT(users->put(*tx, k, std::string(100, static_cast<char>('a' + i % 26))).has_value());
        }
        EXPECT(tx->commit().has_value());
        {
            auto rollback = db->beginWrite();
            EXPECT(users->put(*rollback, "ghost", "x").has_value());
        } // rollback
        EXPECT(db->close().has_value());
    }
    {
        auto db = Database::open(path);
        EXPECT(db.has_value());
        auto users = db->openCollection("users");
        EXPECT(users.has_value());
        EXPECT(*users->count() == 1000);
        EXPECT(*users->get("user_0042") == std::string(100, static_cast<char>('a' + 42 % 26)));
        EXPECT(!*users->contains("ghost"));
        auto prefix = users->scanPrefix("user_01");
        EXPECT(prefix && prefix->size() == 100);
        auto report = db->verify();
        EXPECT(report && report->ok);
        BackupOptions bo;
        auto b = DatabaseBackup::create(*db, dir / "backup.daty", bo);
        EXPECT(b.has_value());
        EXPECT(DatabaseBackup::verify(dir / "backup.daty").has_value());
    }
    std::printf("consumer_cpp: OK\n");
    return 0;
}
