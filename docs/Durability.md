# 내구성 (Durability)

| 모드 | commit이 성공을 반환하는 시점 | 프로세스 비정상 종료 | 전원 차단, OS 크래시 |
|---|---|---|---|
| `Durability::Full` (기본) | WAL 기록 + **OS 동기화 성공** 뒤 | 커밋 보존 — **Verified** (Windows, NTFS) | sync API가 약속을 지키는 저장 장치에서 커밋 보존 — **Unverified** (실기 시험 안 함) |
| `Durability::NoSync` | WAL 기록(OS 캐시) 뒤 | 대개 보존되지만 보장하지 않음 | 마지막 트랜잭션들을 잃을 수 있음. 원자성과 일관성은 유지(전부 또는 전무) |
| `openInMemory` (JournalMode::None) | 메모리 반영 | 없음(메모리 데이터베이스) | 없음 |

## 사용하는 동기화 API

| 플랫폼 | 파일 | 디렉터리 (만들기, 이름 바꾸기 뒤) |
|---|---|---|
| Windows | `FlushFileBuffers` | NTFS 메타데이터 저널에 맡김(디렉터리 핸들 flush 없음) |
| Linux | `fdatasync` | 디렉터리 `fsync` |
| macOS | `fcntl(F_FULLFSYNC)` (지원하지 않는 파일 시스템이면 `fsync`) | 디렉터리 `fsync` |

`std::flush`나 C 런타임 버퍼 flush를 영속화로 여기지 않습니다. 동기화가 실패하면 commit은 실패를 반환하고 데이터베이스는
실패 상태가 됩니다(Linux의 fsync 실패 후 재시도 문제를 피하기 위해, 실패 뒤에는 같은 파일 핸들로 다시 sync를 시도하지 않고
다시 열어 복구하게 합니다).

## 쓰기 순서 요약

1. 커밋: WAL append → (Full) WAL sync → 성공 반환 → 캐시 공개
2. 데이터 파일에 페이지 쓰기(캐시 축출, 체크포인트): 해당 LSN까지 WAL sync를 **먼저** 합니다
3. 체크포인트: WAL sync → 데이터 페이지 쓰기 → 데이터 sync → 새 세대 헤더 쓰기 → 데이터 sync → WAL 비우기
4. 복구: 이미지 쓰기 → 데이터 sync → 새 세대 헤더 → sync → WAL 비우기

자세한 내용은 [WAL.md](WAL.md)와 [Recovery.md](Recovery.md)에 있습니다.

## 디스크 공간 부족

DiskFull은 `ErrorCode::DiskFull`로 보고합니다. WAL에 쓰다가 생기면 commit이 실패하고 데이터베이스는 실패 상태가 됩니다
(이미 커밋된 데이터는 안전합니다). 체크포인트 중에 생기면 체크포인트만 실패하고 WAL이 계속 진실의 원천입니다. 두 경우 모두
장애 주입 시험으로 확인했습니다.

## 시험하지 않은 것

- 실제 전원 차단, OS 크래시, 저장 장치 쓰기 캐시의 동작
- xfs, macOS APFS에서의 크래시 시험(Linux ext4에서는 프로세스 종료 시험만 통과)
- 네트워크 파일 시스템
