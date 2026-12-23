# 데이터 타입

0.1.0의 데이터 모델은 **바이트 Key → 바이트 Value**입니다. 엔진은 값의 내부 구조를 알 필요가 없고, 알지도 않습니다.

## 0.1.0에서 실제로 지원하는 것

| 타입 | 키로 | 값으로 | 방법 |
|---|---|---|---|
| String (UTF-8 포함 임의 바이트) | 예 | 예 | 그대로. 정렬은 바이트 순서이며 Unicode 정렬(collation)이 아닙니다 |
| Binary | 예 | 예 | 그대로 |
| UInt64 (및 더 작은 부호 없는 정수) | 예 | 예 | `encodeU64Key`: 8바이트 빅 엔디언 |
| Int64 (및 더 작은 부호 있는 정수) | 예 | 예 | `encodeI64Key`: 부호 비트를 뒤집은 빅 엔디언(음수 < 0 < 양수) |
| Float64 | 예 | 예 | `encodeF64Key`: 정렬 가능한 IEEE 754 비트. **NaN은 거부**(`InvalidArgument`), **−0.0은 +0.0으로 정규화**, −Inf < 음수 < 0 < 양수 < +Inf |
| 복합 키 | 예 | — | 고정 길이 부분을 앞에 이어 붙이고, 가변 길이 문자열은 맨 끝에 둡니다 |
| 구조화된 값 | — | 예 | 애플리케이션이 직렬화합니다(예: Serivexa로 JSON·바이너리 직렬화 후 저장). 엔진은 해석하지 않습니다 |

Float32, Int8~32, UInt8~32는 64비트로 넓혀서 인코딩하면 순서가 유지됩니다.

## 선언하지 않는 것 (Planned, 0.2.0 이후)

Null, Boolean, Decimal, Date, Time, DateTime, Duration, UUID, Array, Object, 스키마 검증, 형 변환 규칙.

이 타입들은 표현 형식과 비교 규칙(Decimal의 정밀도와 스케일, DateTime의 시간대와 윤초, Array와 Object의 순서 비교,
Unicode collation)을 정하기 전까지 지원한다고 하지 않습니다. 0.2.0의 Schema와 Table에서 설계합니다([ROADMAP.md](../ROADMAP.md)).

## 문자열과 Unicode 정책

- 키와 값 문자열을 검사하거나 정규화하지 않습니다. 같은 문자의 NFC와 NFD는 서로 다른 키입니다.
- 컬렉션 이름만 UTF-8 유효성을 검사합니다(1~255바이트, 제어 문자 금지).
- CLI는 UTF-8이 아닌 키와 값을 JSON에서 `keyBase64` / `valueBase64`로 출력합니다.
