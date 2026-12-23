# 의존성

버전과 SHA-256은 `datoryta.lock.json`에 고정합니다. "최신" 버전을 자동으로 받지 않습니다.

| SDK | 버전 | 쓰는 곳 | 필수 |
|---|---|---|---|
| Axiontela | 0.3.0 | UUID, UTF-8, SHA-256, 오류 변환 | 예 |
| Compressoryta | 0.1.0 | CRC-32C(항상), LZ4·Zstandard(값 압축) | 예 |
| Archivoryta | 0.1.0 | 백업 패키지 | `DATORYTA_ENABLE_ARCHIVE` |
| Serivexa | 0.2.0 | CLI JSON. Archivoryta의 전이 의존 | CLI 또는 Archive |

Nexoryta, Mathoryta, Computoryta는 검토했지만 0.1.0에서 쓰지 않습니다. Cryptoryta는 아직 없으므로 의존하지 않습니다.

의존 방향은 `Datoryta → Archivoryta → Serivexa · Compressoryta → Axiontela`이고 순환이 없습니다. 패키지 설정은 의존 SDK를
`EXACT` 버전으로 찾습니다.

## 모드

| 모드 | 동작 |
|---|---|
| `PACKAGE` (기본) | 잠금 파일의 URL에서 받아 SHA-256을 확인하고 로컬 캐시에 풉니다. 배포 패키지는 이 모드로만 만듭니다 |
| `SYSTEM` | 설치된 SDK를 `find_package`로 찾고 잠금 버전과 비교합니다 |
| `SOURCE` | 형제 폴더의 소스를 `add_subdirectory`합니다. 개발용이며, 패키지가 없는 플랫폼에서 씁니다 |

**현재 잠금 파일의 URL은 개발 PC의 `file://` 경로입니다.** 다른 PC에서 `PACKAGE` 모드로 빌드하려면 의존 SDK가 공개된 뒤
URL을 바꿔야 합니다(릴리스 차단 요소, [CHANGELOG.md](../CHANGELOG.md)).

시험에만 쓰는 doctest는 `tests/third_party/doctest`에 있고 패키지에는 들어가지 않습니다.
