/* C ABI 예제. docs/C_API.md */
#include <datoryta/c_api/datoryta.h>

#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "c_example.daty";
    daty_db* db = NULL;
    if (daty_db_open(path, NULL, &db) != DATY_OK) {
        fprintf(stderr, "open: %s\n", daty_last_error_message());
        return 1;
    }
    daty_collection* players = NULL;
    if (daty_collection_open(db, NULL, "players", 1, DATY_COMPRESSION_NONE, &players) != DATY_OK) {
        fprintf(stderr, "collection: %s\n", daty_last_error_message());
        daty_db_close(db);
        return 1;
    }
    daty_txn* tx = NULL;
    daty_status s = daty_txn_begin(db, DATY_TXN_WRITE, 0, &tx);
    if (s == DATY_OK) {
        s = daty_put(players, tx, "player_1", 8, "Player1", 7, DATY_PUT_UPSERT);
    }
    if (s == DATY_OK) {
        s = daty_txn_commit(tx);
    }
    daty_txn_free(tx); /* 커밋하지 않았으면 rollback */
    if (s != DATY_OK) {
        fprintf(stderr, "write: %s\n", daty_last_error_message());
    }
    daty_buffer value = {0, 0};
    if (daty_get(players, NULL, "player_1", 8, &value) == DATY_OK) {
        printf("player_1 = %.*s\n", (int)value.size, (const char*)value.data);
        daty_buffer_free(&value);
    }
    daty_collection_free(players);
    return daty_db_close(db) == DATY_OK ? 0 : 1;
}
