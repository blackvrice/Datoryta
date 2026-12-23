# 레코드 형식

상태: **Implemented · Verified**.

## 키 규칙

| 항목 | 규칙 |
|---|---|
| 형식 | 임의 바이트열(문자열이든 바이너리든 같음) |
| 빈 키 | 허용하지 않음(`InvalidArgument`) |
| 정렬 | 부호 없는 바이트 사전식(`memcmp`). 앞부분이 같으면 짧은 키가 앞입니다. 로캘이나 Unicode 정규화를 하지 않습니다 |
| 최대 크기 | `min(limits.maxKeySize(기본 1024), maxKeySizeForPage(pageSize))`. 4 KiB 페이지는 992바이트, 8 KiB는 2016바이트. 한 노드에 셀이 최소 4개 들어가도록 정해집니다. 넘으면 `LimitExceeded` |
| 정수 키 | `encodeU64Key` / `encodeI64Key` / `encodeF64Key`([DataTypes.md](DataTypes.md))로 넣으면 숫자 순서가 됩니다 |

## 값 규칙

| 항목 | 규칙 |
|---|---|
| 형식 | 임의 바이트열. 빈 값도 허용합니다 |
| 최대 크기 | `limits.maxValueSize`(기본 256 MiB, 원본 기준). 저장 형식상 상한은 4 GiB − 1입니다 |
| 저장 위치 | `8 + key + value ≤ maxCellSize`이면 리프 셀 안에, 아니면 Overflow 페이지 사슬에 둡니다. `maxCellSize = (pageSize − 56) / 4 − 2`이고, 4 KiB 페이지에서 1008바이트입니다 |
| 압축 | 컬렉션 옵션. 이득이 있을 때만 압축합니다([Compression.md](Compression.md)) |

## B+ Tree 노드 페이지

공통 페이지 헤더(24바이트) 뒤:

| 오프셋 | 형식 | 필드 |
|---|---|---|
| 24 | u16 | cellCount |
| 26 | u16 | 예약 |
| 28 | u32 | 예약 |
| 32 | u64 | link1: Leaf는 다음 리프, Internal은 가장 왼쪽 자식 |
| 40 | u64 | link2: Leaf는 이전 리프, Internal은 0 |
| 48 | u64 | owner: 컬렉션 ID(카탈로그 = 0) |
| 56 | u16[cellCount] | 셀 오프셋 (키 순서) |
| … | | 셀 내용(페이지 끝에서부터 채움) |

**Leaf 셀**: `u16 keyLength · u8 flags · u8 0 · u32 storedValueLength · key · (inline 값 | u64 첫 Overflow 페이지)`

- flags bit0 Overflow: 값이 Overflow 사슬에 있습니다
- flags bit1 Compressed: 저장된 바이트가 압축 헤더 8바이트와 압축 데이터입니다
- 그 밖의 비트나 예약 바이트가 0이 아니면 `Corrupted`

**Internal 셀**: `u16 keyLength · u64 child · key`. `child(i)`의 키 < `keys[i]` ≤ `child(i+1)`의 키입니다.

**Overflow 페이지**: `24 u32 dataLength · 32 u64 next · 40 u64 owner · 48~ data`

**압축 헤더**: `u8 algorithm(1 LZ4 Frame, 2 Zstandard) · u8 0 · u16 0 · u32 originalSize`

## 파싱 검증 (신뢰하지 않는 입력)

`NodeView::parse`는 페이지를 쓰기 전에 다음을 확인합니다.

- 종류
- 셀 수와 슬롯 영역
- 각 셀 오프셋, 길이가 페이지 안에 있는지
- 빈 키가 없는지
- 알 수 없는 플래그
- Overflow 참조가 null이 아닌지
- Internal의 가장 왼쪽 자식

트리를 내려갈 때는 owner와 깊이(`maxTraversalDepth`)를 검사하고, 순회할 때는 키가 엄격하게 증가하는지 검사합니다
(순환 참조 방어). 쓰기 쪽(`writeNode`)도 빈 키나 자식 수가 맞지 않는 노드는 쓰지 않습니다.
