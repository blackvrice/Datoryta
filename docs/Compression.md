# 압축

상태: **값 단위 압축: Implemented · Verified** (Compressoryta 0.1.0, LZ4 Frame · Zstandard). 페이지, 블록, 레코드 묶음 압축은 Planned입니다.
백업 패키지 압축(.tar.zst)은 [BackupRestore.md](BackupRestore.md)를 보세요.

압축 알고리즘을 직접 구현하지 않습니다. 모두 Compressoryta가 제공합니다.

## 사용

```cpp
auto logs = db->createCollection("logs", CollectionOptions{
    .compression = ValueCompression::Zstd,  // None · Lz4 · Zstd
    .compressionLevel = 0,                  // 0 = codec 기본
    .compressionMinSize = 64});             // 이보다 작은 값은 압축하지 않는다
isCompressionSupported(ValueCompression::Zstd);   // 이 빌드에 있는가
```

## 규칙

- 압축은 컬렉션 옵션이며, 값마다 따로 판단합니다.
  1. `compressionMinSize` 미만이면 원본 그대로
  2. 압축 결과 + 8바이트 헤더가 원본의 7/8 이상이면 이득이 없으므로 원본 그대로(압축하기 어려운 데이터에 비용만 들지 않게)
  3. 그 밖에는 `Compressed` 플래그 + 헤더(`algorithm`, `originalSize`) + 압축 데이터로 저장합니다
- 저장되는 정보: 알고리즘 ID, 원본 크기, 압축 크기(셀의 storedValueLength). 무결성은 페이지 CRC-32C가 덮으므로 codec 자체
  체크섬은 끕니다.
- 압축된 값을 처음 쓸 때 파일 헤더에 필수 기능 bit 0(ValueCompression)을 켭니다. 이 기능을 모르는 리더는 파일을 열지 않습니다.

## 압축 해제 방어

- 할당 전에 기록된 원본 크기를 `limits.maxValueSize`와 `limits.maxCompressionOutputSize`와 비교합니다. 넘으면 `LimitExceeded`입니다
  (압축 폭탄).
- 해제 결과 크기가 기록된 크기와 다르거나 codec이 오류를 내면 `Corrupted`입니다. 알 수 없는 알고리즘은 `UnsupportedFeature`입니다.
- 압축 기능 없이 빌드한 라이브러리(`DATORYTA_ENABLE_COMPRESSION=OFF`)는 압축 컬렉션을 만들거나 압축된 값을 읽을 때
  `UnsupportedFeature`를 반환합니다. CRC-32C 때문에 Compressoryta 자체는 항상 링크합니다.

시험: 단위 시험(폭탄, 원본 크기 거짓 기록, 알 수 없는 알고리즘, 압축되지 않는 잡음), 통합 시험(LZ4/Zstd 왕복, 다시 열기),
속성 시험(Zstd 컬렉션), 벤치마크(압축 가능, 압축 어려운 1 KiB 값 — [Performance.md](Performance.md)).
