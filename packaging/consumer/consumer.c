/* 패키지 소비자 (순수 C11): C ABI 로 쓰기 · 읽기 · 커서 */
#include <datoryta/c_api/datoryta.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            fprintf(stderr, "consumer_c: failed at line %d: %s (%s)\n", __LINE__, #expr, daty_last_error_message());   \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)

int main(int argc, char** argv) {
    char path[1024];
    snprintf(path, sizeof path, "%s.daty", argc > 1 ? argv[1] : "work-c");
    remove(path);
    char wal[1100];
    snprintf(wal, sizeof wal, "%s-wal", path);
    remove(wal);
    printf("Datoryta %s (C ABI %u)\n", daty_version_string(), daty_c_abi_version());
    CHECK(daty_c_abi_version() == DATY_C_ABI_VERSION);

    daty_open_options opts;
    daty_open_options_init(&opts);
    opts.mode = DATY_CREATE_NEW;
    daty_db* db = NULL;
    CHECK(daty_db_open(path, &opts, &db) == DATY_OK);
    daty_collection* c = NULL;
    CHECK(daty_collection_open(db, NULL, "items", 1, DATY_COMPRESSION_NONE, &c) == DATY_OK);
    daty_txn* tx = NULL;
    CHECK(daty_txn_begin(db, DATY_TXN_WRITE, 0, &tx) == DATY_OK);
    for (int i = 0; i < 100; ++i) {
        char k[16];
        int n = snprintf(k, sizeof k, "item%03d", i);
        CHECK(daty_put(c, tx, k, (size_t)n, k, (size_t)n, DATY_PUT_UPSERT) == DATY_OK);
    }
    CHECK(daty_txn_commit(tx) == DATY_OK);
    daty_txn_free(tx);

    daty_txn* rt = NULL;
    CHECK(daty_txn_begin(db, DATY_TXN_READ, 0, &rt) == DATY_OK);
    daty_cursor* cur = NULL;
    CHECK(daty_cursor_open(c, rt, &cur) == DATY_OK);
    int count = 0;
    for (daty_status s = daty_cursor_seek_first(cur); s == DATY_OK && daty_cursor_valid(cur);
         s = daty_cursor_next(cur)) {
        ++count;
    }
    daty_cursor_free(cur);
    daty_txn_free(rt);
    CHECK(count == 100);

    daty_buffer v = {0, 0};
    CHECK(daty_get(c, NULL, "item042", 7, &v) == DATY_OK);
    CHECK(v.size == 7 && memcmp(v.data, "item042", 7) == 0);
    daty_buffer_free(&v);
    CHECK(daty_get(c, NULL, "nope", 4, &v) == DATY_ERROR_NOT_FOUND);

    daty_verify_result vr;
    daty_verify_result_init(&vr);
    CHECK(daty_db_verify(db, &vr) == DATY_OK && vr.ok);
    daty_collection_free(c);
    CHECK(daty_db_close(db) == DATY_OK);
    printf("consumer_c: OK\n");
    return 0;
}
