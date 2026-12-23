# Datoryta

Datoryta는 C++23으로 작성한 크로스 플랫폼 임베디드 데이터 저장 SDK입니다. 자체 페이지 기반 저장 엔진, B+ Tree 인덱스,
Write-Ahead Log, 장애 복구, 단일 쓰기 트랜잭션, 백업, C ABI, CLI를 제공합니다. 기존 데이터베이스 라이브러리를 감싼 것이 아닙니다.

- 버전: **0.1.0** (Storage Foundation) — 파일 포맷 1, C ABI 1
- 네임스페이스 `datoryta` (`inline namespace abi_v0_1`), CMake 타깃 `Datoryta::Datoryta`, C ABI 접두사 `daty_`
- 파일: `<name>.daty` (데이터베이스) + `<name>.daty-wal` (WAL) — 둘은 한 쌍입니다
- 라이선스: MIT

> 0.x 버전에서는 C++ API · 파일 포맷이 바뀔 수 있습니다. 파일 포맷 변경 정책은 [docs/Versioning.md](docs/Versioning.md)와
> [docs/Migration.md](docs/Migration.md)를 보세요.

## 빠른 예

```cpp
#include <datoryta/Datoryta.hpp>
using namespace datoryta;

auto db = Database::open("application.daty", DatabaseOptions{});
if (!db) return 1;

auto users = db->openOrCreateCollection("users");
if (!users) return 1;

auto tx = db->beginWrite();
if (!tx) return 1;
if (auto r = users->put(*tx, "user_0001", "Player"); !r) return 1;   // 실패하면 tx 소멸 시 rollback
if (auto c = tx->commit(); !c) return 1;                              // Durability::Full: WAL fsync 후 반환

auto value   = users->get("user_0001");        // Result<std::string>, 없으면 ErrorCode::NotFound
auto results = users->scanPrefix("user_");     // Result<std::vector<Record>>
```

CLI:

```
datoryta create game.daty
datoryta put game.daty players player_1 "Player1"
datoryta get game.daty players player_1
datoryta scan game.daty players --json
datoryta verify game.daty
datoryta backup game.daty backup.daty
```

## 0.1.0 기능 상태

상태 표기: **Verified** (자동 시험으로 확인) · **Implemented** (구현, 시험 범위 제한) · **Partial** · **Planned** · **Unverified**

| 영역 | 상태 | 비고 |
|---|---|---|
| 자체 페이지 저장 엔진, FileStorage · MemoryStorage | Verified | Windows x64 (MSVC) |
| 파일 포맷 1 (헤더 · 페이지 체크섬 · 기능 플래그 · 버전 검사) | Verified | [docs/FileFormat.md](docs/FileFormat.md) |
| 페이지 크기 4 / 8 / 16 / 32 / 64 KiB | Verified | 기본 4 KiB |
| Buffer Pool (LRU, Pin, Dirty, WAL 규칙) | Verified | |
| Key-Value Store (put/get/getInto/erase/contains/scan*/clear/count, Insert/Update/Upsert, 배치) | Verified | std::map 참조 모델 비교 |
| Collection (생성 · 열기 · 삭제 · 이름 변경 · 목록, 트랜잭션) | Verified | |
| B+ Tree Primary Index (분할 · 병합 · 범위 · 접두사 · 검증) | Verified | |
| Single Writer / Multiple Readers 트랜잭션, RAII rollback | Verified | 읽기는 Repeatable Read 스냅샷 |
| WAL · 체크포인트 · 복구 (프로세스 종료) | Verified | 자식 프로세스 종료 시험 14개 지점 |
| 전원 장애 · OS 크래시 내구성 | Unverified | fsync / FlushFileBuffers 사용, 실기 시험 안 함 |
| 값 압축 (LZ4 · Zstd, Compressoryta) | Verified | 선택 기능 |
| 백업 · 복원 · 백업 패키지 (.tar.zst, Archivoryta) | Verified | 패키지는 선택 기능 |
| 무결성 검사 · 통계 · 내보내기 / 가져오기 (CLI) | Verified | |
| C ABI | Verified | C11 시험 |
| CLI | Verified | cmake -P 시험 |
| Linux x64 (GCC 14, Clang 20) | Partial | 전체 시험 통과(ext4). Archive 기능 · 패키지는 미확인 — [docs/PlatformSupport.md](docs/PlatformSupport.md) |
| macOS · ARM64 · CI | Unverified | 프리셋 · CI 정의만 있음 |
| SQL · 스키마 · 보조 인덱스 · MVCC · 암호화 · 서버 | Planned | [ROADMAP.md](ROADMAP.md) |

## 문서

- 시작: [GettingStarted](docs/GettingStarted.md) · [Installation](docs/Installation.md) · [Build](docs/Build.md) · [Dependencies](docs/Dependencies.md)
- 엔진: [Architecture](docs/Architecture.md) · [StorageEngine](docs/StorageEngine.md) · [FileFormat](docs/FileFormat.md) ·
  [PageManager](docs/PageManager.md) · [BufferPool](docs/BufferPool.md) · [RecordFormat](docs/RecordFormat.md) ·
  [DataTypes](docs/DataTypes.md) · [Collections](docs/Collections.md) · [IndexEngine](docs/IndexEngine.md) · [QueryEngine](docs/QueryEngine.md)
- 트랜잭션 · 복구: [Transactions](docs/Transactions.md) · [Concurrency](docs/Concurrency.md) · [WAL](docs/WAL.md) ·
  [Recovery](docs/Recovery.md) · [Durability](docs/Durability.md) · [ThreadSafety](docs/ThreadSafety.md)
- 기능: [Compression](docs/Compression.md) · [BackupRestore](docs/BackupRestore.md) · [Integrity](docs/Integrity.md) · [Migration](docs/Migration.md)
- 경계: [C_API](docs/C_API.md) · [CLI](docs/CLI.md) · [MemoryOwnership](docs/MemoryOwnership.md) · [Security](docs/Security.md)
- 운영: [Performance](docs/Performance.md) · [PlatformSupport](docs/PlatformSupport.md) · [Versioning](docs/Versioning.md)
- 변경과 계획: [CHANGELOG](CHANGELOG.md)(릴리스 차단 요소 포함) · [ROADMAP](ROADMAP.md)

## 빌드

```powershell
.\build.cmd --preset windows-msvc
.\build.cmd --build --preset windows-msvc-debug
.\build.cmd ctest --preset windows-msvc-debug
```

의존 SDK (Axiontela 0.3.0, Compressoryta 0.1.0, 선택: Serivexa 0.2.0, Archivoryta 0.1.0) 는 `datoryta.lock.json`에 버전과
SHA-256으로 고정되어 있고, 구성 단계에서 바이너리 패키지를 받아 검증합니다. 자세한 내용은 [docs/Build.md](docs/Build.md).
