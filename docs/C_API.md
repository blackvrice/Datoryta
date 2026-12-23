# C ABI

상태: **Implemented · Verified** (`tests/c_api/test_c_api.c`(C11, /W4 /WX), 패키지 소비자 `consumer.c`).

헤더: `#include <datoryta/c_api/datoryta.h>`. 같은 라이브러리(`Datoryta::Datoryta`)에 들어 있습니다(`DATORYTA_BUILD_C_API`, 기본 ON).
C, C#(P/Invoke), Rust(FFI), Python(ctypes/cffi), Java(JNA/Panama), Nova 바인딩이 이 경계 위에 만들어질 수 있도록 설계했습니다.
0.1.0에는 다른 언어 바인딩이 포함되어 있지 않습니다.

## 규칙

| 항목 | 규칙 |
|---|---|
| 이름 | 접두사 `daty_`, 형식 `daty_<대상>_<동작>`, 상수는 `DATY_` |
| 반환 | 모든 연산 함수는 `daty_status`를 반환합니다(`DATY_OK = 0`, 오류 코드는 C++ `ErrorCode`와 같은 값, 추가만 함) |
| 오류 정보 | 스레드별 `daty_last_error_code()` / `daty_last_error_message()` (UTF-8, 다음 호출까지 유효), `daty_status_name()` |
| 예외 | C++ 예외는 경계를 넘지 않습니다. `bad_alloc`은 `DATY_ERROR_OUT_OF_MEMORY`, 그 밖은 `DATY_ERROR_INTERNAL` |
| 핸들 | 불투명 `daty_db` · `daty_txn` · `daty_collection` · `daty_cursor`. 해제 순서는 cursor → txn → collection → db. db를 먼저 닫으면 남은 핸들은 `INVALID_STATE`이고, 해제는 여전히 해야 합니다 |
| 정수 | 고정 폭(`uint32_t`, `uint64_t`, `int32_t`). 불리언 출력은 `int32_t` |
| 바이트열 | 키와 값은 (포인터, `uint64_t` 길이). NUL이 필요 없고 0바이트를 포함할 수 있습니다. 입력은 호출 동안만 빌립니다 |
| 문자열 | 경로와 이름은 UTF-8, NUL 종료. Windows에서도 UTF-8 경로를 받습니다 |
| SDK 할당 메모리 | `daty_buffer{data, size}` → `daty_buffer_free`(빈 버퍼, 두 번 해제도 안전). 호출자 버퍼에 받으려면 `daty_get_into`(모자라면 `BUFFER_TOO_SMALL`, 필요한 크기는 `out_size`) |
| 빌린 포인터 | `daty_cursor_key` / `daty_cursor_value`의 결과는 커서가 다시 움직이거나 해제되기 전까지 유효 |
| 구조체 버전 | 첫 필드 `struct_size`. `daty_*_init`이 채웁니다. 라이브러리는 `struct_size`까지만 읽고 씁니다(필드는 끝에만 추가). 최소 크기보다 작으면 `INVALID_ARGUMENT` |
| 트랜잭션 | `txn == NULL`이면 그 호출만의 트랜잭션을 씁니다(쓰기는 만들고 커밋). 커서는 txn이 필요합니다 |
| 스레드 | db와 collection 핸들은 공유 가능. txn과 cursor는 한 번에 한 스레드 |
| 버전 | `daty_version_string()`, `daty_c_abi_version()` == `DATY_C_ABI_VERSION`(1) |

## 함수

| 영역 | 함수 |
|---|---|
| 정보 | `daty_version_string` · `daty_c_abi_version` · `daty_compression_supported` · `daty_last_error_code` · `daty_last_error_message` · `daty_status_name` · `daty_buffer_free` |
| 데이터베이스 | `daty_open_options_init` · `daty_db_open` · `daty_db_open_memory` · `daty_db_close` · `daty_db_checkpoint` · `daty_db_sync` · `daty_db_info_init` · `daty_db_info_get` · `daty_verify_result_init` · `daty_db_verify` |
| 트랜잭션 | `daty_txn_begin(db, DATY_TXN_READ \| DATY_TXN_WRITE, timeout_ms, &txn)` · `daty_txn_commit` · `daty_txn_rollback` · `daty_txn_id` · `daty_txn_free`(커밋하지 않은 쓰기는 rollback) |
| 컬렉션 | `daty_collection_open(db, txn, name, create_if_missing, compression, &c)` · `daty_collection_free` · `daty_collection_drop` · `daty_collection_rename` · `daty_collection_list`(NUL 구분 이름들) · `daty_collection_count` |
| 데이터 | `daty_put(c, txn, key, n, value, n, DATY_PUT_*)` · `daty_get` · `daty_get_into` · `daty_contains` · `daty_erase` |
| 커서 | `daty_cursor_open` · `seek_first` · `seek_last` · `seek`(≥) · `seek_for_prev`(≤) · `next` · `prev` · `valid` · `key` · `value` · `daty_cursor_free` |
| 백업 | `daty_backup_create(db, target, DATY_BACKUP_OVERWRITE \| DATY_BACKUP_NO_VERIFY)` · `daty_backup_verify` · `daty_backup_restore` |

## 예

```c
daty_db* db = NULL;
if (daty_db_open("game.daty", NULL, &db) != DATY_OK) { puts(daty_last_error_message()); return 1; }
daty_collection* players = NULL;
daty_collection_open(db, NULL, "players", 1, DATY_COMPRESSION_NONE, &players);
daty_txn* tx = NULL;
daty_txn_begin(db, DATY_TXN_WRITE, 0, &tx);
daty_put(players, tx, "player_1", 8, "Player1", 7, DATY_PUT_UPSERT);
daty_txn_commit(tx);
daty_txn_free(tx);
daty_buffer v = {0};
if (daty_get(players, NULL, "player_1", 8, &v) == DATY_OK) { /* v.data, v.size */ daty_buffer_free(&v); }
daty_collection_free(players);
daty_db_close(db);
```

전체 예제는 `examples/c_example.c`, 시험은 `tests/c_api/test_c_api.c`에 있습니다.
