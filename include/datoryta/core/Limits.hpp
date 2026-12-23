#pragma once
// DatabaseLimits — 데이터베이스 파일과 외부 입력을 신뢰하지 않는다. docs/Security.md
//
// 모든 한도는 열 때 DatabaseOptions::limits 로 정한다 (파일에 저장하지 않는다 — 같은 파일을 더 엄격한 한도로 열 수 있다).
// 한도를 넘으면 ErrorCode::LimitExceeded. kUnlimited 는 "한도 없음".
//
// 키 크기의 실제 상한은 min(maxKeySize, maxKeySizeForPage(pageSize)) 다: 한 B+ Tree 노드가 항상 최소 4 개의 셀을
// 담도록 페이지 크기에서 정해진다 (4 KiB 페이지 = 992 바이트, 8 KiB = 2016 바이트 ... — docs/RecordFormat.md).

#include <datoryta/core/Types.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

struct DatabaseLimits {
    u64 maxDatabaseSize = 1 * kTiB;          // 데이터베이스 파일 크기 (페이지 수 × 페이지 크기)
    u32 maxKeySize = 1024;                   // 키 바이트 (페이지 크기에 따른 상한과 작은 쪽)
    u64 maxValueSize = 256 * kMiB;           // 값 바이트 (압축 전 원본)
    u32 maxCollectionCount = 4096;           // 한 데이터베이스의 컬렉션 수
    u64 maxCacheSize = 4 * kGiB;             // DatabaseOptions::cacheSize 의 상한
    u64 maxBatchSize = 1'000'000;            // putBatch · eraseBatch 한 번의 항목 수
    u64 maxTransactionSize = 1 * kGiB;       // 한 쓰기 트랜잭션이 바꾼 페이지의 바이트 합 (메모리에 머문다)
    u64 maxCompressionOutputSize = 256 * kMiB; // 압축 해제 출력 상한 (압축 폭탄 방어 — 값 원본 크기와 별도로 확인)
    u32 maxTraversalDepth = 64;              // B+ Tree 높이 (순환 페이지 참조 · 무한 하강 방어)
    u64 maxWalSize = 4 * kGiB;               // 복구 시 읽는 WAL 크기 (읽기 전용 복구는 WAL 이미지를 메모리에 둔다)
    u64 maxScanResults = 10'000'000;         // scan() 이 한 번에 돌려주는 레코드 수 (커서는 제한 없음)

    [[nodiscard]] static DatabaseLimits defaults() noexcept { return {}; }
};

// 페이지 크기가 허락하는 최대 키 크기 (바이트). 지원하지 않는 페이지 크기는 0
[[nodiscard]] DATORYTA_API u32 maxKeySizeForPage(u32 pageSize) noexcept;

} // namespace datoryta
