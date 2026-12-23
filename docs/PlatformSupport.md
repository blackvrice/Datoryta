# 플랫폼 지원

**Verified**는 이 버전의 시험을 실제로 실행해 통과한 조합입니다. 빌드 설정이나 CI 정의만 있는 것은 **Unverified**입니다.

| 플랫폼 | 컴파일러 | 구성 | 상태 |
|---|---|---|---|
| Windows 11 x64 (NTFS) | MSVC 2022 | 정적·공유 Debug·Release, minimal Debug, ASan Debug | **Verified** |
| Linux x64 (Ubuntu 24.04, Docker/WSL2) | GCC 14.2 | 정적 Debug·Release | **Partial** (아래) |
| Linux x64 (Ubuntu 24.04, Docker/WSL2) | Clang 20.1 | ASan + UBSan Debug | **Partial** (아래) |
| Windows ARM64, Linux ARM64 | | | Unverified |
| macOS x64 / ARM64 | Apple Clang | 프리셋만 있음 | Unverified |
| GitHub Actions (`.github/workflows/ci.yml`) | | | Unverified (실행한 적 없음) |

## Linux에서 확인한 것과 못 한 것

- 확인: 전체 doctest 47개, C ABI 시험, CLI 시험이 GCC Debug·Release 빌드와 ASan+UBSan 빌드에서 통과했습니다. SOURCE 모드이고 Archive 기능은 껐습니다.
- 시험 파일은 ext4(Docker 볼륨)에 두었습니다. 프로세스 종료 복구를 `fdatasync`를 쓰는 실제 파일 시스템에서 확인했습니다.
  VM이나 전원이 꺼지는 경우와 xfs는 **Unverified**입니다.
- Linux용 바이너리 패키지는 만들지 않았습니다. Axiontela 0.3.0의 Linux 패키지가 잠금 파일에 없습니다.
- Clang 19는 libstdc++ 14의 `<chrono>`를 컴파일하지 못합니다. Clang 20을 쓰세요.

## 새니타이저와 퍼징

| 도구 | 결과 |
|---|---|
| ASan (MSVC) | 전체 시험 통과 |
| ASan + UBSan (Clang 20, Linux) | 전체 시험 통과 |
| TSan (Clang 20, Linux) | **Partial**: 동시성·백업 시험 6개를 30회 반복, 경쟁 보고 없음. 전체 시험은 컨테이너에서 끝까지 돌리지 못함 |
| libFuzzer (`fuzz_open`, ASan+UBSan) | **Partial**: 빈 코퍼스 약 102만 회, 정상 DB·WAL 시드로 60초씩 4개 프로세스 약 46만 회. 충돌 없음 |

- TSan 실행 파일은 이 컨테이너에서 대부분 `main` 이전에 종료됐습니다. TSan은 주소 무작위화를 꺼야 하는데 Docker의 seccomp가 막습니다.
  단순한 `datoryta version`도 40회 중 39회 그랬습니다. 자식 프로세스를 쓰는 크래시·CLI 시험은 그래서 TSan으로 확인하지 못했습니다.
- 퍼징은 시드 이후 커버리지가 거의 늘지 않았습니다. 변형한 입력 대부분을 페이지 체크섬이 거부하기 때문입니다. 체크섬 뒤의 파서를
  깊이 확인하려면 체크섬을 다시 계산하는 변형기가 필요합니다(Planned).
