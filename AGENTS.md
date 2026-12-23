# AGENTS.md — Datoryta 작업 지침 (사람 · 자동화 에이전트 공통)

## 빌드 · 테스트
- Windows: PowerShell에서 `.\build.cmd <cmake 인자>`(VS 환경을 잡음. Git Bash에는 cmake가 PATH에 없음).
  `.\build.cmd --preset windows-msvc` → `.\build.cmd --build --preset windows-msvc-debug` → `.\build.cmd ctest --preset windows-msvc-debug`
- 변형: `windows-msvc-shared` · `windows-msvc-asan` · `windows-msvc-minimal`. Linux: `linux-*` 프리셋(SOURCE 모드, 형제 폴더 체크아웃)
- `build.cmd`가 찍는 "vswhere.exe is not recognized"는 무해합니다. Python은 `py`를 쓰세요(`python`은 스토어 스텁일 수 있음).

## 규칙
- **정확성, 데이터 보존, 복구가 성능보다 먼저입니다.**
- 쓰기 순서(WAL → 데이터 → 헤더 → WAL 비우기)를 바꾸면 `docs/WAL.md`, `docs/Recovery.md`를 함께 고치고 크래시 지점을 추가하세요.
- 디스크 형식을 바꾸면 포맷 버전 또는 Feature Flag를 올리고 `docs/FileFormat.md`를 고치세요. 구조체 메모리를 그대로 쓰지 마세요.
- 손상된 파일을 초기화하거나 사용자 데이터를 지우지 마세요. 바꿔야 하면 보존 이름으로 옮긴 뒤 바꾸세요.
- 파일에서 온 크기, 개수, 페이지 ID는 모두 검사한 뒤 쓰세요. 검사 전에 그 크기로 할당하지 마세요.
- 오류는 `Result<T>` / `Status`로 돌려줍니다. 공개 API 경계 밖으로 예외를 내보내지 않습니다(`detail::guarded`).
- 구현하지 않은 기능은 공개 헤더에 두지 않습니다. 이 빌드에 없는 기능은 `UnsupportedFeature`로 거부합니다.
- 압축은 Compressoryta, 암호화는 향후 Cryptoryta. 직접 구현하지 않습니다. CRC와 SHA-256은 인증이 아닙니다.
- 코드 주석은 한국어, 오류 메시지는 영어입니다.
- 문서의 상태 표기는 실제 시험 결과와 맞추세요. 측정하지 않은 수치를 쓰지 마세요.

## 테스트
- `tests/{unit,integration,property,fault,crash,fuzz}`(doctest), `tests/c_api`(C11), `tests/cli`(cmake -P)
- 내부 심볼을 쓰는 단위 시험은 정적 빌드에서만 돕니다.
- B+ Tree를 고치면 작은 트리만으로 충분하지 않습니다. 큰 셀·긴 키 회귀 시험과 1M 벤치마크(끝에 `verify()`)까지 돌리세요.
  형제 합치기 결함은 1M 규모에서야 드러났습니다.

## 배포
`tools/package.cmake` → `tools/test_consumer.cmake`. 둘 다 통과해야 합니다([docs/Build.md](docs/Build.md)).
