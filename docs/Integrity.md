# 무결성 검사와 통계

상태: **Implemented · Verified**.

## `Database::verify(VerifyOptions)` → `IntegrityReport`

읽기 트랜잭션 하나(일관된 스냅샷) 안에서 다음을 검사합니다.

| 대상 | 검사 |
|---|---|
| 헤더 | 체크섬, 버전, 범위(열 때) |
| 모든 페이지 | 체크섬, ID, 종류, 버전 |
| 카탈로그 | 이름 유효성, ID 중복과 범위, 디스크립터 버전, 개수 = 헤더 |
| 각 B+ Tree | 키 엄격 오름차순, 부모 구분 키 범위, 리프 깊이 동일, 형제 연결(prev/next 상호 일치, 키 순서), owner, 빈 리프, 높이 ≤ maxTraversalDepth |
| 값 | Overflow 사슬 길이·소유자·끝, 압축 값 해제(`readValues`) |
| 레코드 수 | 트리를 센 값 = 디스크립터 |
| Free List | 범위, 종류(Free), 순환과 중복, 개수 = 헤더 |
| 페이지 소속 (`checkPageAccounting`) | 모든 페이지가 트리·Overflow·Free List 중 정확히 한 곳에 속함. 이중 참조와 고아 페이지를 보고 |

결과는 `ok`, `issues`(코드, 페이지, 컬렉션, 메시지, 최대 `maxIssues`), `pagesChecked`, `recordsChecked`, `collectionsChecked`,
`freePages`, `unreferencedPages`입니다. 검사는 데이터를 고치지 않습니다(**읽기 전용**). 손상된 데이터를 자동으로 지우거나
"복구"하지 않습니다.

## 통계

- `info()`: 경로, ID, 포맷 버전, 페이지 크기와 수, Free 페이지, 파일·WAL 크기, 마지막 트랜잭션, WAL 세대, 컬렉션 수,
  필수 기능, 생성 시각, 읽기 전용, 실패 상태, 내구성 모드
- `statistics()`: info + 캐시(`CacheStatistics`) + IO(읽은·쓴 페이지, 체크포인트 수, 커밋 수, 복구한 트랜잭션) + 컬렉션별
  (높이, 리프·내부·Overflow 페이지, 키와 저장된 값 바이트)
- `recoveryReport()`: [Recovery.md](Recovery.md)

## 유지보수 기능 상태

| 기능 | 상태 |
|---|---|
| Integrity Check, Index Validation, Free Page 검사 | Implemented · Verified |
| Database / Storage Statistics | Implemented |
| Checkpoint | Implemented · Verified |
| Export / Import | Implemented (CLI, JSON Lines — [CLI.md](CLI.md)). C++ API는 없습니다 |
| 일관된 Backup | Implemented · Verified |
| Compact, Vacuum(파일 축소), Index Rebuild | Planned. Free 페이지는 재사용되지만 파일은 줄어들지 않습니다. 지금 파일을 줄이려면 백업(새 파일에 사용 중인 페이지만 복사)이 아니라 export → 새 데이터베이스 → import를 쓰세요 |
