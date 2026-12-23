/* C ABI 시험 (순수 C11). 인자: 작업 폴더 */
#include <datoryta/c_api/datoryta.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define EXPECT(cond)                                                                                                   \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "%s:%d: EXPECT(%s) failed — last error: %s\n", __FILE__, __LINE__, #cond,                  \
                    daty_last_error_message());                                                                        \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

#define EXPECT_OK(expr) EXPECT((expr) == DATY_OK)

static void join(char* out, size_t cap, const char* dir, const char* name) {
    snprintf(out, cap, "%s/%s", dir, name);
}

static void test_basic(const char* dir) {
    char path[1024];
    join(path, sizeof path, dir, "c.daty");
    daty_open_options o;
    daty_open_options_init(&o);
    EXPECT(o.struct_size == sizeof o);
    EXPECT(o.page_size == 4096u);

    daty_db* db = NULL;
    EXPECT_OK(daty_db_open(path, &o, &db));
    EXPECT(db != NULL);

    daty_collection* users = NULL;
    EXPECT_OK(daty_collection_open(db, NULL, "users", 1, DATY_COMPRESSION_NONE, &users));

    daty_txn* tx = NULL;
    EXPECT_OK(daty_txn_begin(db, DATY_TXN_WRITE, 0, &tx));
    EXPECT_OK(daty_put(users, tx, "user_0001", 9, "Player", 6, DATY_PUT_UPSERT));
    const unsigned char binKey[] = {0, 1, 2, 0, 255};
    const unsigned char binVal[] = {9, 0, 9};
    EXPECT_OK(daty_put(users, tx, binKey, sizeof binKey, binVal, sizeof binVal, DATY_PUT_UPSERT));
    EXPECT(daty_put(users, tx, "user_0001", 9, "X", 1, DATY_PUT_INSERT_ONLY) == DATY_ERROR_ALREADY_EXISTS);
    EXPECT(daty_last_error_code() == DATY_ERROR_ALREADY_EXISTS);
    EXPECT(strlen(daty_last_error_message()) > 0);
    EXPECT(daty_put(users, tx, "", 0, "X", 1, DATY_PUT_UPSERT) == DATY_ERROR_INVALID_ARGUMENT);
    EXPECT_OK(daty_txn_commit(tx));
    EXPECT(daty_txn_id(tx) >= 1u);
    daty_txn_free(tx);

    daty_buffer value = {0, 0};
    EXPECT_OK(daty_get(users, NULL, "user_0001", 9, &value));
    EXPECT(value.size == 6 && memcmp(value.data, "Player", 6) == 0);
    daty_buffer_free(&value);
    EXPECT(value.data == NULL);
    daty_buffer_free(&value); /* 두 번 해제도 안전 */

    EXPECT_OK(daty_get(users, NULL, binKey, sizeof binKey, &value));
    EXPECT(value.size == 3 && memcmp(value.data, binVal, 3) == 0);
    daty_buffer_free(&value);

    EXPECT(daty_get(users, NULL, "missing", 7, &value) == DATY_ERROR_NOT_FOUND);
    EXPECT(strcmp(daty_status_name(DATY_ERROR_NOT_FOUND), "NotFound") == 0);

    char small[2];
    uint64_t size = 0;
    EXPECT(daty_get_into(users, NULL, "user_0001", 9, small, sizeof small, &size) == DATY_ERROR_BUFFER_TOO_SMALL);
    EXPECT(size == 6);
    char big[16];
    EXPECT_OK(daty_get_into(users, NULL, "user_0001", 9, big, sizeof big, &size));
    EXPECT(size == 6 && memcmp(big, "Player", 6) == 0);

    int32_t found = 0;
    EXPECT_OK(daty_contains(users, NULL, "user_0001", 9, &found));
    EXPECT(found == 1);

    /* 커서 */
    for (int i = 0; i < 100; ++i) {
        char k[32];
        snprintf(k, sizeof k, "k%03d", i);
        EXPECT_OK(daty_put(users, NULL, k, strlen(k), k, strlen(k), DATY_PUT_UPSERT));
    }
    daty_txn* rt = NULL;
    EXPECT_OK(daty_txn_begin(db, DATY_TXN_READ, 0, &rt));
    daty_cursor* cur = NULL;
    EXPECT_OK(daty_cursor_open(users, rt, &cur));
    EXPECT_OK(daty_cursor_seek(cur, "k", 1));
    int n = 0;
    while (daty_cursor_valid(cur)) {
        const uint8_t* kd = NULL;
        uint64_t ks = 0;
        EXPECT_OK(daty_cursor_key(cur, &kd, &ks));
        if (ks == 0 || kd[0] != 'k') {
            break;
        }
        const uint8_t* vd = NULL;
        uint64_t vs = 0;
        EXPECT_OK(daty_cursor_value(cur, &vd, &vs));
        EXPECT(vs == ks && memcmp(vd, kd, ks) == 0);
        ++n;
        EXPECT_OK(daty_cursor_next(cur));
    }
    EXPECT(n == 100);
    EXPECT_OK(daty_cursor_seek_last(cur));
    EXPECT(daty_cursor_valid(cur));
    daty_cursor_free(cur);
    EXPECT_OK(daty_txn_commit(rt)); /* 읽기 트랜잭션 끝내기 */
    daty_txn_free(rt);

    /* 롤백 */
    EXPECT_OK(daty_txn_begin(db, DATY_TXN_WRITE, 0, &tx));
    int32_t erased = 0;
    EXPECT_OK(daty_erase(users, tx, "k000", 4, &erased));
    EXPECT(erased == 1);
    EXPECT_OK(daty_txn_rollback(tx));
    daty_txn_free(tx);
    EXPECT_OK(daty_contains(users, NULL, "k000", 4, &found));
    EXPECT(found == 1);

    /* 해제만 (커밋하지 않음) = rollback */
    EXPECT_OK(daty_txn_begin(db, DATY_TXN_WRITE, 0, &tx));
    EXPECT_OK(daty_put(users, tx, "temp", 4, "t", 1, DATY_PUT_UPSERT));
    daty_txn_free(tx);
    EXPECT_OK(daty_contains(users, NULL, "temp", 4, &found));
    EXPECT(found == 0);

    /* 읽기 트랜잭션으로 쓰기 */
    EXPECT_OK(daty_txn_begin(db, DATY_TXN_READ, 0, &rt));
    EXPECT(daty_put(users, rt, "a", 1, "b", 1, DATY_PUT_UPSERT) == DATY_ERROR_INVALID_ARGUMENT);
    daty_txn_free(rt);

    /* 컬렉션 관리 */
    daty_collection* other = NULL;
    EXPECT(daty_collection_open(db, NULL, "nope", 0, DATY_COMPRESSION_NONE, &other) == DATY_ERROR_NOT_FOUND);
    EXPECT(other == NULL);
    EXPECT_OK(daty_collection_open(db, NULL, "zeta", 1, DATY_COMPRESSION_NONE, &other));
    EXPECT_OK(daty_collection_rename(db, NULL, "zeta", "omega"));
    daty_buffer names = {0, 0};
    uint64_t count = 0;
    EXPECT_OK(daty_collection_list(db, NULL, &names, &count));
    EXPECT(count == 2);
    EXPECT(names.size == strlen("omega") + 1 + strlen("users") + 1);
    EXPECT(strcmp((const char*)names.data, "omega") == 0);
    daty_buffer_free(&names);
    EXPECT_OK(daty_collection_drop(db, NULL, "omega"));
    EXPECT(daty_put(other, NULL, "a", 1, "b", 1, DATY_PUT_UPSERT) == DATY_ERROR_NOT_FOUND);
    daty_collection_free(other);

    uint64_t records = 0;
    EXPECT_OK(daty_collection_count(users, NULL, &records));
    EXPECT(records == 102);

    daty_db_info info;
    daty_db_info_init(&info);
    EXPECT_OK(daty_db_info_get(db, &info));
    EXPECT(info.page_size == 4096u);
    EXPECT(info.collection_count == 1);
    EXPECT(info.read_only == 0);

    daty_verify_result vr;
    daty_verify_result_init(&vr);
    EXPECT_OK(daty_db_verify(db, &vr));
    EXPECT(vr.ok == 1);

    /* 백업 · 복원 */
    char backup[1024], restored[1024];
    join(backup, sizeof backup, dir, "c-backup.daty");
    join(restored, sizeof restored, dir, "c-restored.daty");
    EXPECT_OK(daty_db_checkpoint(db));
    EXPECT_OK(daty_backup_create(db, backup, 0));
    EXPECT(daty_backup_create(db, backup, 0) == DATY_ERROR_ALREADY_EXISTS);
    daty_verify_result_init(&vr);
    EXPECT_OK(daty_backup_verify(backup, &vr));
    EXPECT(vr.ok == 1);
    EXPECT_OK(daty_backup_restore(backup, restored, 0));

    daty_collection_free(users);
    EXPECT_OK(daty_db_close(db));

    /* 다시 열기 · 읽기 전용 */
    daty_open_options ro;
    daty_open_options_init(&ro);
    ro.mode = DATY_OPEN_EXISTING;
    ro.flags = DATY_OPEN_READ_ONLY;
    EXPECT_OK(daty_db_open(restored, &ro, &db));
    EXPECT_OK(daty_collection_open(db, NULL, "users", 0, DATY_COMPRESSION_NONE, &users));
    EXPECT_OK(daty_get(users, NULL, "user_0001", 9, &value));
    EXPECT(value.size == 6);
    daty_buffer_free(&value);
    EXPECT(daty_put(users, NULL, "x", 1, "y", 1, DATY_PUT_UPSERT) == DATY_ERROR_READ_ONLY);
    daty_collection_free(users);
    EXPECT_OK(daty_db_close(db));
}

static void test_errors(const char* dir) {
    daty_db* db = (daty_db*)0x1;
    char path[1024];
    join(path, sizeof path, dir, "missing.daty");
    daty_open_options o;
    daty_open_options_init(&o);
    o.mode = DATY_OPEN_EXISTING;
    EXPECT(daty_db_open(path, &o, &db) == DATY_ERROR_NOT_FOUND);
    EXPECT(db == NULL);
    EXPECT(daty_db_open(NULL, &o, &db) == DATY_ERROR_INVALID_ARGUMENT);
    EXPECT(daty_db_open(path, &o, NULL) == DATY_ERROR_INVALID_ARGUMENT);
    /* struct_size 가 너무 작다 */
    o.struct_size = 4;
    EXPECT(daty_db_open(path, &o, &db) == DATY_ERROR_INVALID_ARGUMENT);
    daty_open_options_init(&o);
    o.flags = 0x80000000u;
    EXPECT(daty_db_open(path, &o, &db) == DATY_ERROR_INVALID_ARGUMENT);
    EXPECT(daty_db_close(NULL) == DATY_OK);
    daty_txn_free(NULL);
    daty_cursor_free(NULL);
    daty_collection_free(NULL);
    EXPECT(daty_cursor_valid(NULL) == 0);
    EXPECT(daty_c_abi_version() == DATY_C_ABI_VERSION);
    EXPECT(strcmp(daty_version_string(), DATORYTA_VERSION_STRING) == 0);
    EXPECT(daty_compression_supported(DATY_COMPRESSION_NONE) == 1);
    EXPECT(daty_compression_supported(77u) == 0);

    /* 메모리 데이터베이스 */
    EXPECT_OK(daty_db_open_memory(NULL, &db));
    daty_collection* c = NULL;
    EXPECT_OK(daty_collection_open(db, NULL, "m", 1, DATY_COMPRESSION_NONE, &c));
    EXPECT_OK(daty_put(c, NULL, "k", 1, "v", 1, DATY_PUT_UPSERT));
    /* db 를 먼저 닫아도 남은 핸들은 안전하게 실패한다 */
    EXPECT_OK(daty_db_close(db));
    daty_buffer b = {0, 0};
    EXPECT(daty_get(c, NULL, "k", 1, &b) == DATY_ERROR_INVALID_STATE);
    daty_collection_free(c);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: c_api_test <work-dir>\n");
        return 2;
    }
    test_basic(argv[1]);
    test_errors(argv[1]);
    if (g_failures) {
        fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    printf("c_api_test: all checks passed\n");
    return 0;
}
