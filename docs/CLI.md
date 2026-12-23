# CLI

상태: **Implemented · Verified**. SDK와 같은 트랜잭션·한도·덮어쓰기 정책을 따릅니다.

```
datoryta create game.daty
datoryta put game.daty players player_1 "Player1"
datoryta get game.daty players player_1
datoryta scan game.daty players --prefix player_ --limit 10
datoryta verify game.daty
datoryta backup game.daty backup.daty
```

| 명령 | 동작 |
|---|---|
| `create <db>` | 새 데이터베이스(`--page-size`). 있으면 실패 |
| `info` · `stats` · `collections <db>` | 상태, 통계, 컬렉션 목록 |
| `put <db> <collection> <key> <value>` | 저장. 컬렉션이 없으면 만듭니다. `--insert`, `--update`, `--value-file`, `--hex-key`, `--hex-value`, `--compression` |
| `get <db> <collection> <key>` | 값을 원본 바이트 그대로 출력. `--hex`, `--json`, `-o <파일>` |
| `erase <db> <collection> <key>` | 삭제 |
| `scan <db> <collection>` | 키 순서 출력. `--prefix`, `--from`, `--to`(배타), `--reverse`, `--limit`, `--keys-only` |
| `verify <db>` | 전체 무결성 검사 |
| `checkpoint <db>` | WAL을 데이터 파일에 반영 |
| `backup <db> <target>` · `restore <backup> <target>` | [BackupRestore.md](BackupRestore.md). `--package`는 `.tar.zst` |
| `export <db> <out.jsonl>` · `import <db> <in.jsonl>` | JSON Lines |
| `version` | 버전과 기능 |

전체 옵션은 `datoryta help`가 출력합니다. `-`로 시작하는 키나 값은 옵션으로 해석되므로 `--hex-key` / `--hex-value`로 넣으세요.

## 종료 코드

| 코드 | 의미 |
|---|---|
| 0 | 성공 |
| 1 | 오류 |
| 2 | 사용법 오류 |
| 3 | `verify`가 문제를 찾음 |
| 4 | 키 없음 (`get`, `erase`) |

손상이 심해 데이터베이스를 열 수 없으면 `verify`도 1을 반환합니다.

## 동작 규칙

- `--json`이면 결과를 stdout에 JSON으로 출력합니다. 오류는 `{"ok":false,"error":…,"message":…,"context":…}`이고 stderr에도 씁니다.
- UTF-8이 아닌 키와 값은 `keyBase64` / `valueBase64` 필드로 나옵니다.
- 읽기 명령과 `backup`은 데이터베이스를 읽기 전용으로 엽니다. 쓰기 명령에 `--read-only`를 주면 거부합니다.
- 이미 있는 파일은 `--force` 없이 바꾸지 않습니다. `restore --force`는 이전 데이터베이스를 보존하고, `backup --force`는 이전 백업을 지웁니다.
- 실행할 때마다 데이터베이스를 열고 닫으므로, 많은 데이터는 `import`로 넣으세요.

## export 형식 (v1)

```
{"format":"datoryta-export","version":1}
{"collection":"players","key":"player_1","value":"Player1"}
{"collection":"bin","keyBase64":"AP8Q","valueBase64":"3q2+7wA="}
```

- export는 한 스냅샷에서 모든 컬렉션을 씁니다. **컬렉션의 압축 옵션과 빈 컬렉션은 담지 않습니다.** 그대로 보존하려면 `backup`을 쓰세요.
- import는 이미 있는 데이터베이스에 upsert합니다. `--batch`(기본 10,000건)마다 커밋하므로, 중간에 실패하면 앞의 배치는 남습니다.
  전부 아니면 전무로 하려면 `--batch 0`을 쓰세요.
