/* Datoryta C ABI — C · C# · Rust · Python · Java · Nova 에서 부르는 안정 경계. docs/C_API.md
 *
 * 규칙
 *  - 모든 함수는 daty_status 를 돌려준다 (DATY_OK = 0). 실패하면 스레드별 마지막 오류 (daty_last_error_message) 에 원인이 남는다.
 *    (예외: daty_version_string · daty_status_name · daty_last_error_* · daty_cursor_valid · *_free 함수)
 *  - C++ 예외 · STL 타입은 경계를 넘지 않는다 (내부에서 모두 잡아 DATY_ERROR_INTERNAL · DATY_ERROR_OUT_OF_MEMORY 로 바꾼다).
 *  - 핸들 (daty_db · daty_txn · daty_collection · daty_cursor) 은 불투명하다. 짝이 되는 *_free / daty_db_close 로만 해제한다.
 *    해제 순서: cursor → txn → collection → db. db 를 먼저 닫으면 남은 핸들의 연산은 DATY_ERROR_INVALID_STATE 가 된다
 *    (해제는 여전히 해야 한다).
 *  - 키 · 값은 (포인터, 길이) 바이트열이다 — NUL 종료가 필요 없고 0 바이트를 담을 수 있다. 입력은 호출 동안만 빌린다.
 *  - 이름 · 경로 문자열은 UTF-8, NUL 종료.
 *  - 라이브러리가 채운 daty_buffer 는 daty_buffer_free 로 해제한다 (빈 버퍼 · 두 번 해제도 안전).
 *  - daty_cursor_key / daty_cursor_value 가 돌려주는 포인터는 커서가 소유한다 — 커서를 다시 움직이거나 해제하기 전까지 유효.
 *  - 구조체 버전 관리: 첫 필드 struct_size 에 sizeof(구조체) 를 넣는다 (daty_*_init 이 채운다). 라이브러리는 struct_size 까지만
 *    읽고 쓴다 — 새 버전에서 구조체 끝에 필드가 늘어도 예전 바이너리가 동작한다. 최소 크기보다 작으면 DATY_ERROR_INVALID_ARGUMENT.
 *  - 정수는 고정 폭 (uint32_t · uint64_t · int32_t). 불리언 출력은 int32_t (0 / 1).
 *  - txn 인자가 NULL 이면 그 호출만의 트랜잭션을 쓴다 (쓰기는 만들고 커밋한다).
 *  - 스레드 안전: db · collection 핸들은 여러 스레드에서 함께 써도 된다. txn · cursor 핸들은 한 번에 한 스레드만.
 *    마지막 오류는 스레드별이다.
 */
#ifndef DATORYTA_C_API_H
#define DATORYTA_C_API_H

#include <stddef.h>
#include <stdint.h>

#include <datoryta/core/Version.hpp>

#if defined(DATORYTA_SHARED)
#  if defined(_WIN32)
#    if defined(DATORYTA_BUILDING)
#      define DATY_API __declspec(dllexport)
#    else
#      define DATY_API __declspec(dllimport)
#    endif
#  else
#    define DATY_API __attribute__((visibility("default")))
#  endif
#else
#  define DATY_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DATY_C_ABI_VERSION 1u

/* ---- 상태 코드 (C++ datoryta::ErrorCode 와 같은 값 — 바꾸거나 재사용하지 않고 끝에 추가만 한다) ---- */
typedef int32_t daty_status;
#define DATY_OK 0
#define DATY_ERROR_UNKNOWN 1
#define DATY_ERROR_INVALID_ARGUMENT 2
#define DATY_ERROR_INVALID_STATE 3
#define DATY_ERROR_NOT_FOUND 4
#define DATY_ERROR_ALREADY_EXISTS 5
#define DATY_ERROR_IO 6
#define DATY_ERROR_PERMISSION_DENIED 7
#define DATY_ERROR_DISK_FULL 8
#define DATY_ERROR_BUSY 9
#define DATY_ERROR_READ_ONLY 10
#define DATY_ERROR_UNSUPPORTED_FORMAT 11
#define DATY_ERROR_UNSUPPORTED_FEATURE 12
#define DATY_ERROR_CORRUPTED 13
#define DATY_ERROR_CHECKSUM_MISMATCH 14
#define DATY_ERROR_LIMIT_EXCEEDED 15
#define DATY_ERROR_TRANSACTION_FAILED 16
#define DATY_ERROR_OUT_OF_MEMORY 17
#define DATY_ERROR_COMPRESSION 18
#define DATY_ERROR_BUFFER_TOO_SMALL 19
#define DATY_ERROR_TIMEOUT 20
#define DATY_ERROR_INTERNAL 21

/* ---- enum 값 ---- */
#define DATY_OPEN_OR_CREATE 0u
#define DATY_OPEN_EXISTING 1u
#define DATY_CREATE_NEW 2u

/* daty_open_options.flags */
#define DATY_OPEN_READ_ONLY 0x1u
#define DATY_OPEN_NO_SYNC 0x2u              /* Durability::NoSync — 커밋이 WAL 을 동기화하지 않는다 */
#define DATY_OPEN_NO_CHECKPOINT_ON_CLOSE 0x4u
#define DATY_OPEN_NO_PRESERVE_DISCARDED_WAL 0x8u

#define DATY_PUT_UPSERT 0u
#define DATY_PUT_INSERT_ONLY 1u
#define DATY_PUT_UPDATE_ONLY 2u

#define DATY_COMPRESSION_NONE 0u
#define DATY_COMPRESSION_LZ4 1u
#define DATY_COMPRESSION_ZSTD 2u

#define DATY_TXN_READ 0u
#define DATY_TXN_WRITE 1u

/* daty_backup_* flags */
#define DATY_BACKUP_OVERWRITE 0x1u
#define DATY_BACKUP_NO_VERIFY 0x2u

/* ---- 불투명 핸들 ---- */
typedef struct daty_db daty_db;
typedef struct daty_txn daty_txn;
typedef struct daty_collection daty_collection;
typedef struct daty_cursor daty_cursor;

/* 라이브러리가 할당한 바이트열 — daty_buffer_free 로 해제 */
typedef struct daty_buffer {
    uint8_t* data;
    uint64_t size;
} daty_buffer;

typedef struct daty_open_options {
    uint32_t struct_size;
    uint32_t mode;               /* DATY_OPEN_OR_CREATE · DATY_OPEN_EXISTING · DATY_CREATE_NEW */
    uint32_t flags;              /* DATY_OPEN_* */
    uint32_t page_size;          /* 새 데이터베이스: 4096 · 8192 · 16384 · 32768 · 65536 */
    uint64_t cache_size;         /* 바이트 */
    uint64_t wal_checkpoint_size;/* 바이트, 0 = 자동 체크포인트 끔 */
    uint32_t lock_timeout_ms;
    uint32_t reserved0;
    uint64_t max_key_size;       /* 0 = 기본값 (DatabaseLimits) */
    uint64_t max_value_size;     /* 0 = 기본값 */
} daty_open_options;

typedef struct daty_db_info {
    uint32_t struct_size;
    uint32_t page_size;
    uint64_t page_count;
    uint64_t free_page_count;
    uint64_t file_size;
    uint64_t wal_size;
    uint64_t last_committed_transaction;
    uint64_t collection_count;
    uint32_t format_version;
    int32_t read_only;
    int32_t failed;
    uint32_t reserved0;
} daty_db_info;

typedef struct daty_verify_result {
    uint32_t struct_size;
    int32_t ok;
    uint64_t issue_count;
    uint64_t pages_checked;
    uint64_t records_checked;
    uint64_t unreferenced_pages;
} daty_verify_result;

/* ---- 버전 · 오류 ---- */
DATY_API const char* daty_version_string(void);
DATY_API uint32_t daty_c_abi_version(void);
/* 이 빌드에 압축 기능 (DATY_COMPRESSION_*) 이 있는가 */
DATY_API int32_t daty_compression_supported(uint32_t compression);
/* 이 스레드의 마지막 오류 (없으면 DATY_OK · 빈 문자열). 포인터는 이 스레드의 다음 Datoryta 호출까지 유효 */
DATY_API daty_status daty_last_error_code(void);
DATY_API const char* daty_last_error_message(void);
DATY_API const char* daty_status_name(daty_status status);

DATY_API void daty_buffer_free(daty_buffer* buffer);

/* ---- 데이터베이스 ---- */
DATY_API void daty_open_options_init(daty_open_options* options);
/* options 는 NULL 이면 기본값 */
DATY_API daty_status daty_db_open(const char* path, const daty_open_options* options, daty_db** out_db);
DATY_API daty_status daty_db_open_memory(const daty_open_options* options, daty_db** out_db);
/* 체크포인트 후 닫고 핸들을 해제한다 (오류가 나도 핸들은 해제된다). NULL 이면 아무것도 하지 않는다 */
DATY_API daty_status daty_db_close(daty_db* db);
DATY_API daty_status daty_db_checkpoint(daty_db* db);
DATY_API daty_status daty_db_sync(daty_db* db);
DATY_API void daty_db_info_init(daty_db_info* info);
DATY_API daty_status daty_db_info_get(daty_db* db, daty_db_info* out_info);
DATY_API void daty_verify_result_init(daty_verify_result* result);
DATY_API daty_status daty_db_verify(daty_db* db, daty_verify_result* out_result);

/* ---- 트랜잭션 ---- */
DATY_API daty_status daty_txn_begin(daty_db* db, uint32_t kind, uint32_t lock_timeout_ms, daty_txn** out_txn);
/* 쓰기 트랜잭션: 커밋. 읽기 트랜잭션: 끝낸다. 핸들은 남는다 (daty_txn_free) */
DATY_API daty_status daty_txn_commit(daty_txn* txn);
DATY_API daty_status daty_txn_rollback(daty_txn* txn);
DATY_API uint64_t daty_txn_id(const daty_txn* txn);
/* 커밋하지 않은 쓰기 트랜잭션은 rollback 한다 */
DATY_API void daty_txn_free(daty_txn* txn);

/* ---- 컬렉션 ---- */
/* create_if_missing 이 0 이 아니면 없을 때 만든다 (compression 은 새로 만들 때만) */
DATY_API daty_status daty_collection_open(daty_db* db, daty_txn* txn, const char* name, int32_t create_if_missing,
                                          uint32_t compression, daty_collection** out_collection);
DATY_API void daty_collection_free(daty_collection* collection);
DATY_API daty_status daty_collection_drop(daty_db* db, daty_txn* txn, const char* name);
DATY_API daty_status daty_collection_rename(daty_db* db, daty_txn* txn, const char* from, const char* to);
/* 이름들을 이름 순서로, 각 이름 뒤에 NUL 을 붙여 이어 담는다. out_count 는 NULL 이어도 된다 */
DATY_API daty_status daty_collection_list(daty_db* db, daty_txn* txn, daty_buffer* out_names, uint64_t* out_count);
DATY_API daty_status daty_collection_count(daty_collection* collection, daty_txn* txn, uint64_t* out_count);

/* ---- 레코드 ---- */
DATY_API daty_status daty_put(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                              const void* value, uint64_t value_size, uint32_t mode);
/* 없으면 DATY_ERROR_NOT_FOUND */
DATY_API daty_status daty_get(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                              daty_buffer* out_value);
/* 호출자 버퍼에. 값 크기는 항상 out_size 에. capacity 가 모자라면 DATY_ERROR_BUFFER_TOO_SMALL (버퍼는 바뀌지 않는다) */
DATY_API daty_status daty_get_into(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                                   void* buffer, uint64_t capacity, uint64_t* out_size);
DATY_API daty_status daty_contains(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                                   int32_t* out_found);
/* out_erased (NULL 가능): 지웠으면 1, 없었으면 0 */
DATY_API daty_status daty_erase(daty_collection* collection, daty_txn* txn, const void* key, uint64_t key_size,
                                int32_t* out_erased);

/* ---- 커서 (txn 필수 — 트랜잭션보다 먼저 해제한다) ---- */
DATY_API daty_status daty_cursor_open(daty_collection* collection, daty_txn* txn, daty_cursor** out_cursor);
DATY_API daty_status daty_cursor_seek_first(daty_cursor* cursor);
DATY_API daty_status daty_cursor_seek_last(daty_cursor* cursor);
DATY_API daty_status daty_cursor_seek(daty_cursor* cursor, const void* key, uint64_t key_size);
DATY_API daty_status daty_cursor_seek_for_prev(daty_cursor* cursor, const void* key, uint64_t key_size);
DATY_API daty_status daty_cursor_next(daty_cursor* cursor);
DATY_API daty_status daty_cursor_prev(daty_cursor* cursor);
/* 레코드 위에 있으면 1 */
DATY_API int32_t daty_cursor_valid(const daty_cursor* cursor);
DATY_API daty_status daty_cursor_key(daty_cursor* cursor, const uint8_t** out_data, uint64_t* out_size);
DATY_API daty_status daty_cursor_value(daty_cursor* cursor, const uint8_t** out_data, uint64_t* out_size);
DATY_API void daty_cursor_free(daty_cursor* cursor);

/* ---- 백업 ---- */
DATY_API daty_status daty_backup_create(daty_db* db, const char* target_path, uint32_t flags);
DATY_API daty_status daty_backup_verify(const char* backup_path, daty_verify_result* out_result);
DATY_API daty_status daty_backup_restore(const char* backup_path, const char* target_path, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* DATORYTA_C_API_H */
