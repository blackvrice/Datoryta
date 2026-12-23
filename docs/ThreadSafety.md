# 스레드 안전성

| 객체 | 여러 스레드에서 함께 사용 | 비고 |
|---|---|---|
| `Database` | 가능 | 이동 전용 공유 핸들. `close()`는 다른 스레드의 사용과 겹치지 않게 호출하세요(닫힌 뒤 연산은 `InvalidState`) |
| `Collection` | 가능 | 컬렉션 ID로 가리키는 가벼운 핸들 |
| `ReadTransaction` · `WriteTransaction` | **불가**(한 번에 한 스레드) | 다른 스레드로 넘기는 것은 됩니다(이동). 스레드 하나에 쓰기 트랜잭션 하나 |
| `Cursor` | 불가 | 트랜잭션보다 먼저 끝나야 합니다 |
| `RecordView` / 커서의 `key()` · `value()` | 다음 이동까지만 유효 | |
| `DatabaseBackup`(정적 함수) | 가능 | 백업은 자체 읽기 트랜잭션을 씁니다 |
| C ABI 핸들 | 위와 같음 | 오류 정보(`daty_last_error_*`)는 스레드별 |

라이브러리는 전역 가변 상태를 두지 않습니다(시험용 크래시 훅 제외 — 시험 빌드에서만 설정됩니다).
예외는 라이브러리 밖으로 던지지 않습니다. `std::bad_alloc`은 `ErrorCode::OutOfMemory`(C ABI는 `DATY_ERROR_OUT_OF_MEMORY`)로 바꿉니다.

ThreadSanitizer는 **Partial**입니다. Linux에서 동시성·백업 시험을 30회 반복했고 경쟁 보고가 없었습니다([PlatformSupport.md](PlatformSupport.md)).
