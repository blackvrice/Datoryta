# 버전 정책

| 대상 | 0.1.0 값 | 규칙 |
|---|---|---|
| SDK 버전 | 0.1.0 (`VERSION`, `versionInfo().string`, `DATORYTA_VERSION_STRING`) | SemVer. 0.x에서는 MINOR가 바뀌면 호환이 깨질 수 있습니다 |
| C++ ABI | `inline namespace abi_v0_1` | 0.x: 같은 MAJOR.MINOR끼리만 바이너리 호환. 패키지 설정은 `SameMinorVersion` |
| C ABI | `DATY_C_ABI_VERSION` = 1 (`daty_c_abi_version()`) | 함수 시그니처를 바꾸거나 지우면 올립니다. 구조체는 `struct_size`로 버전을 관리하며, 필드는 끝에만 추가합니다 |
| 파일 포맷 | 1 (`DATORYTA_FILE_FORMAT_VERSION`) | [FileFormat.md](FileFormat.md) 7절, [Migration.md](Migration.md) |
| WAL 포맷 | 1 | WAL은 체크포인트 때 비워지므로 버전 사이에 넘겨줄 필요가 없습니다. 열 때 이 라이브러리가 아는 버전이어야 합니다 |
| export 형식 | `datoryta-export` v1 | 하위 호환 유지 |
| 백업 패키지 | `datoryta-backup` formatVersion 1 | 하위 호환 유지 |

1.0.0부터 공개 C++ API, C ABI, 파일 포맷의 안정성을 약속합니다. 그 전에는 CHANGELOG에 호환성 변경을 적습니다.
