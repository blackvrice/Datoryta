# 마이그레이션

## 파일 포맷 마이그레이션

0.1.0은 첫 번째 포맷(버전 1)이므로 **이전 버전 데이터베이스가 없습니다**. 정책은 다음과 같습니다.

- **0.x 동안 파일 포맷이 바뀔 수 있습니다.** 바뀌면 formatVersion과 minReaderVersion을 올리고 [CHANGELOG.md](../CHANGELOG.md)에 적습니다.
- 새 버전이 옛 포맷을 읽을 수 있으면, 옛 파일을 **열 때 자동으로 고쳐 쓰지 않습니다**. 업그레이드는 명시적인 작업(향후 CLI
  `datoryta upgrade` 또는 API)으로만 하고, 원본을 보존 이름으로 남깁니다.
- 새 버전이 옛 포맷을 읽지 못하면(0.x에서는 가능) 이전 버전의 CLI로 `export`하고 새 버전에서 `import`하는 경로를 제공합니다.
  JSON Lines export 형식(`datoryta-export` v1)은 포맷 변경과 독립적으로 유지합니다.
- 옛 리더가 새 파일을 만나면 `minReaderVersion`과 필수 기능 비트로 **명시적 오류**(`UnsupportedFormat` / `UnsupportedFeature`)를
  반환합니다. 조용히 잘못 읽지 않습니다.
- 1.0.0부터는 포맷 안정성과 마이그레이션을 보장합니다([Versioning.md](Versioning.md)).

## 데이터(스키마) 마이그레이션

0.1.0에는 스키마가 없으므로 데이터 마이그레이션 API도 없습니다(Planned, 0.2.0). 값의 구조를 바꾸려면 애플리케이션이 쓰기
트랜잭션 안에서 읽고 다시 써야 합니다. 이 작업은 원자적입니다.
