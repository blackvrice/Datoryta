#pragma once
// 명시적 오류 처리. 공개 함수는 예외를 던지지 않고 Result<T> 를 돌려준다.
//
//   auto db = datoryta::Database::open("game.daty");
//   if (!db) { std::println("{}", db.error().describe()); return 1; }
//
// - ErrorCode 값은 C ABI (daty_status) 와 같은 숫자다 — 값을 바꾸거나 재사용하지 않고 끝에 추가만 한다.
// - 지원하지 않는 기능 · 형식은 성공처럼 처리하지 않고 UnsupportedFormat / UnsupportedFeature 를 돌려준다.
// - Axiontela 의 Result 체계와 잇는다: toAxiontelaError() · fromAxiontelaError().
// 스레드 안전: 값 타입.

#include <expected>
#include <string>
#include <string_view>
#include <type_traits>

#include <axiontela/base/Error.hpp>

#include <datoryta/core/Types.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

enum class ErrorCode : u32 {
    Unknown = 1,
    InvalidArgument = 2,      // 잘못된 인자 · 옵션 (빈 키, 잘못된 페이지 크기, 잘못된 컬렉션 이름 ...)
    InvalidState = 3,         // 객체가 그 동작을 할 수 없는 상태 (끝난 트랜잭션, 닫힌 데이터베이스, 실패한 트랜잭션 ...)
    NotFound = 4,             // 키 · 컬렉션 · 파일 없음
    AlreadyExists = 5,        // Insert 모드에서 키가 이미 있다 · 같은 이름의 컬렉션 · 대상 파일이 이미 있다
    IoError = 6,              // 파일 읽기 · 쓰기 · 동기화 실패
    PermissionDenied = 7,     // 운영체제가 접근을 거부
    DiskFull = 8,             // 디스크 공간 부족 (ENOSPC · ERROR_DISK_FULL)
    Busy = 9,                 // 잠금을 제한 시간 안에 얻지 못했다 (다른 프로세스 · 다른 쓰기 트랜잭션 · 읽기 트랜잭션)
    ReadOnly = 10,            // 읽기 전용으로 연 데이터베이스에 쓰기
    UnsupportedFormat = 11,   // 알 수 없는 파일 · 이 리더보다 새로운 포맷 버전 · 지원하지 않는 페이지 크기
    UnsupportedFeature = 12,  // 알 수 없는 필수 Feature Flag · 이 빌드에 없는 기능 (압축 등)
    Corrupted = 13,           // 손상된 헤더 · 페이지 · 인덱스 · WAL (구조 오류, 잘못된 페이지 ID, 순환 참조 ...)
    ChecksumMismatch = 14,    // 페이지 · 헤더 · WAL · 백업 체크섬 불일치
    LimitExceeded = 15,       // DatabaseLimits 초과 (키 · 값 크기, 배치 크기, 트랜잭션 크기, 데이터베이스 크기 ...)
    TransactionFailed = 16,   // 트랜잭션이 이전 오류로 실패 상태 — rollback 만 할 수 있다
    OutOfMemory = 17,         // 메모리 할당 실패
    CompressionError = 18,    // 압축 · 해제 백엔드 (Compressoryta) 오류
    BufferTooSmall = 19,      // 사용자 출력 버퍼가 작다 (C ABI)
    Timeout = 20,             // 작업이 제한 시간을 넘었다
    InternalError = 21,       // 라이브러리 내부 오류 (버그)
};
inline constexpr ErrorCode kLastErrorCode = ErrorCode::InternalError;

[[nodiscard]] DATORYTA_API std::string_view errorCodeName(ErrorCode code) noexcept;
// 가장 가까운 Axiontela 범주
[[nodiscard]] DATORYTA_API axiontela::ErrorCode toAxiontelaCode(ErrorCode code) noexcept;

struct Error {
    ErrorCode code = ErrorCode::Unknown;
    std::string message; // 사람이 읽는 원인 (영어)
    std::string context; // 대상: 파일 경로 · 컬렉션 이름 · 페이지 ID 등. 없으면 빈 문자열
    i32 systemCode = 0;  // 운영체제 오류 번호 (errno · GetLastError). 없으면 0

    // "Corrupted: <message> [<context>]"
    [[nodiscard]] DATORYTA_API std::string describe() const;
    [[nodiscard]] DATORYTA_API axiontela::Error toAxiontelaError() const;
};

template <class T>
using Result = std::expected<T, Error>;
using Status = Result<void>;

[[nodiscard]] inline std::unexpected<Error> makeError(ErrorCode code, std::string message, std::string context = {},
                                                      i32 systemCode = 0) {
    return std::unexpected<Error>(Error{code, std::move(message), std::move(context), systemCode});
}

// Axiontela 오류를 옮긴다 (NotFound · AlreadyExists · PermissionDenied · IoError · OutOfMemory · Timeout 은 같은 뜻으로)
[[nodiscard]] DATORYTA_API Error fromAxiontelaError(const axiontela::Error& error);

template <class T>
[[nodiscard]] axiontela::Result<T> toAxiontelaResult(Result<T>&& r) {
    if (r) {
        if constexpr (std::is_void_v<T>) {
            return {};
        } else {
            return std::move(*r);
        }
    }
    return std::unexpected<axiontela::Error>(r.error().toAxiontelaError());
}

} // namespace datoryta
