# 빌드

요구: CMake 3.28 이상, Ninja, C++23 컴파일러. 실제로 확인한 조합은 [PlatformSupport.md](PlatformSupport.md)에 있습니다.

## Windows

`build.cmd`가 Visual Studio 환경을 잡고 CMake를 실행합니다. PowerShell에서 실행하세요.

```powershell
.\build.cmd --preset windows-msvc
.\build.cmd --build --preset windows-msvc-debug
.\build.cmd ctest --preset windows-msvc-debug
```

| 프리셋 | 내용 |
|---|---|
| `windows-msvc` | 정적, 모든 기능 |
| `windows-msvc-shared` | 공유 라이브러리 |
| `windows-msvc-asan` | AddressSanitizer |
| `windows-msvc-minimal` | 압축, Archive, CLI, C API 없음 |
| `linux-gcc` · `linux-clang` · `linux-clang-asan` · `linux-clang-tsan` | 의존 SDK는 형제 폴더 소스(SOURCE 모드) |
| `macos-clang` | 정의만 있음(Unverified) |

## 옵션

| 옵션 | 기본 | 의미 |
|---|---|---|
| `DATORYTA_BUILD_SHARED` | OFF | 공유 라이브러리 |
| `DATORYTA_ENABLE_COMPRESSION` | ON | 값 압축(LZ4, Zstandard) |
| `DATORYTA_ENABLE_ARCHIVE` | ON | `.tar.zst` 백업 패키지 |
| `DATORYTA_BUILD_C_API` | ON | C ABI |
| `DATORYTA_BUILD_CLI` · `_TESTS` · `_EXAMPLES` · `_BENCHMARKS` | 최상위 프로젝트일 때 ON | |
| `DATORYTA_BUILD_FUZZERS` | OFF | libFuzzer 대상(Clang) |
| `DATORYTA_ENABLE_SANITIZERS` / `DATORYTA_ENABLE_TSAN` | OFF | ASan(+UBSan) / TSan |
| `DATORYTA_WARNINGS_AS_ERRORS` | OFF (프리셋은 ON) | |
| `DATORYTA_INSTALL` | ON | 설치 규칙 |
| `DATORYTA_DEPENDENCY_MODE` | PACKAGE | `PACKAGE` · `SYSTEM` · `SOURCE` ([Dependencies.md](Dependencies.md)) |

## 패키지 만들기와 확인

```powershell
.\build.cmd --build --preset windows-msvc-debug
```
```powershell
.\build.cmd --build --preset windows-msvc-release
```
```powershell
.\build.cmd -DPRESET=windows-msvc -P tools/package.cmake
```
```powershell
.\build.cmd -DPACKAGE_DIR=out/packages/Datoryta-0.1.0-windows-x64-msvc -P tools/test_consumer.cmake
```

`test_consumer.cmake`는 패키지만 사용해 외부 C++·C 프로젝트와 예제를 빌드하고 실행한 뒤, 패키지의 CLI도 확인합니다.
