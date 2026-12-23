# 설치

## 바이너리 패키지

`Datoryta-<버전>-<플랫폼>[-shared].zip`(Windows) 또는 `.tar.gz`를 풀면 됩니다.

| 경로 | 내용 |
|---|---|
| `include/` | 공개 헤더 (`datoryta/Datoryta.hpp`, `datoryta/c_api/datoryta.h`) |
| `lib/` | 라이브러리. Debug는 접미사 `d` |
| `lib/cmake/Datoryta/` | CMake 패키지 설정, 의존성 잠금 파일 |
| `bin/` | `datoryta` CLI (공유 패키지는 DLL 포함) |
| `licenses/` | `LICENSE`, `THIRD_PARTY_NOTICES.md` |
| `examples/`, `docs/` | 독립 빌드되는 예제, 문서 |
| `manifest.json`, `checksums.sha256` | 구성·의존성·파일 해시 |

**의존 SDK는 패키지에 들어 있지 않습니다.** `manifest.json`의 `dependencies`에 적힌 정확한 버전이 필요합니다.
Axiontela 0.3.0과 Compressoryta 0.1.0은 항상, Archivoryta 0.1.0과 Serivexa 0.2.0은 백업 패키지 기능이 켜진 패키지에서 필요합니다.

```powershell
cmake -S . -B build "-DCMAKE_PREFIX_PATH=C:/sdk/Datoryta;C:/sdk/Axiontela;C:/sdk/Compressoryta;C:/sdk/Archivoryta;C:/sdk/Serivexa"
```

## 제약

- 정적·공유 라이브러리 모두 C++ API는 **같은 컴파일러 툴셋과 런타임**(MSVC는 `/MD`, `/MDd`)을 전제로 합니다. 다른 컴파일러나
  언어에서는 C ABI를 쓰세요.
- 공유 패키지를 쓰면 실행 파일이 `Datoryta` DLL을 찾을 수 있어야 합니다(같은 폴더 또는 `PATH`).

## 소스에서 설치

```powershell
.\build.cmd --preset windows-msvc
.\build.cmd --build --preset windows-msvc-release
.\build.cmd --install build/windows-msvc --config Release --prefix C:/sdk/Datoryta
```
