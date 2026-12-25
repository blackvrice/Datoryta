#include <doctest/doctest.h>

#include <datoryta/Datoryta.hpp>

#include <string>

using namespace datoryta;

TEST_CASE("Datoryta v0.2: SecondaryIndex put, update, remove, rebuild, and query") {
    auto db = Database::openInMemory();
    REQUIRE(db.has_value());
    auto users = db->openOrCreateCollection("users");
    REQUIRE(users.has_value());

    // 값 형식 "role:name" 에서 role 부분을 보조 키로 추출
    auto extractor = [](std::string_view, std::string_view value) -> std::optional<std::string> {
        const auto colon = value.find(':');
        if (colon == std::string_view::npos) return std::nullopt;
        return std::string(value.substr(0, colon));
    };

    auto byRole = SecondaryIndex::openOrCreate(*db, *users, "by_role", extractor);
    REQUIRE(byRole.has_value());

    {
        auto tx = db->beginWrite();
        REQUIRE(tx.has_value());
        REQUIRE(byRole->putIndexed(*tx, "u1", "admin:Alice").has_value());
        REQUIRE(byRole->putIndexed(*tx, "u2", "member:Bob").has_value());
        REQUIRE(byRole->putIndexed(*tx, "u3", "admin:Charlie").has_value());
        REQUIRE(tx->commit().has_value());
    }

    auto admins = byRole->findPrimaryKeys("admin");
    REQUIRE(admins.has_value());
    REQUIRE(admins->size() == 2u);
    CHECK((*admins)[0] == "u1");
    CHECK((*admins)[1] == "u3");

    // u1 역할 변경 (admin -> guest) 시 기존 admin 인덱스에서 제거되고 guest 로 이동해야 함
    {
        auto tx = db->beginWrite();
        REQUIRE(tx.has_value());
        REQUIRE(byRole->putIndexed(*tx, "u1", "guest:Alice").has_value());
        auto removed = byRole->removeIndexed(*tx, "u2");
        REQUIRE(removed.has_value());
        CHECK(*removed);
        REQUIRE(tx->commit().has_value());
    }

    auto adminsAfter = byRole->findRecords("admin");
    REQUIRE(adminsAfter.has_value());
    REQUIRE(adminsAfter->size() == 1u);
    CHECK((*adminsAfter)[0].key == "u3");
    CHECK((*adminsAfter)[0].value == "admin:Charlie");

    auto guests = byRole->findPrimaryKeys("guest");
    REQUIRE(guests.has_value());
    REQUIRE(guests->size() == 1u);
    CHECK((*guests)[0] == "u1");

    // rebuild 검증
    {
        auto tx = db->beginWrite();
        REQUIRE(tx.has_value());
        REQUIRE(byRole->rebuild(*tx).has_value());
        REQUIRE(tx->commit().has_value());
    }
    auto guestsRebuilt = byRole->findPrimaryKeys("guest");
    REQUIRE(guestsRebuilt.has_value());
    CHECK(guestsRebuilt->size() == 1u);
}

TEST_CASE("Datoryta v0.2: SchemaValidator key/value constraints and collection validation") {
    auto db = Database::openInMemory();
    REQUIRE(db.has_value());
    auto items = db->openOrCreateCollection("items");
    REQUIRE(items.has_value());

    SchemaValidator schema;
    schema.requireKeyPrefix("item:")
          .keyLengthRange(6, 64)
          .valueLengthRange(1, 256)
          .requireUtf8Value(true)
          .addRule("json_object", [](std::string_view, std::string_view v) {
              return !v.empty() && v.front() == '{' && v.back() == '}';
          });

    {
        auto tx = db->beginWrite();
        REQUIRE(tx.has_value());
        CHECK(schema.validatedPut(*items, *tx, "item:001", R"({"name":"sword"})").has_value());
        CHECK_FALSE(schema.validatedPut(*items, *tx, "bad:001", R"({"name":"sword"})").has_value());
        CHECK_FALSE(schema.validatedPut(*items, *tx, "item:002", "not-json").has_value());
        REQUIRE(tx->commit().has_value());
    }

    auto validCount = schema.validateCollection(*items);
    REQUIRE(validCount.has_value());
    CHECK(*validCount == 1u);
}
