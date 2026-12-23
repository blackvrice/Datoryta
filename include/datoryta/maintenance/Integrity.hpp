#pragma once
// 무결성 검사 · 통계 결과 타입. docs/Integrity.md
//
// Database::verify() 는 데이터베이스의 커밋된 상태 전체를 검사한다 (읽기 트랜잭션 하나 안에서):
//   헤더 · 모든 도달 가능한 페이지의 체크섬 · 페이지 종류 · B+ Tree 불변 조건 (키 정렬 · 구분 키 경계 · 균일한 높이 ·
//   형제 연결) · 레코드 수 · Overflow 사슬 길이 · Free List (순환 · 범위) · 페이지 회계 (모든 페이지가 정확히 한 곳에서
//   쓰이는가 — 누수 · 이중 참조). 데이터를 고치거나 지우지 않는다.

#include <string>
#include <vector>

#include <datoryta/core/Error.hpp>

namespace datoryta::inline DATORYTA_ABI_NAMESPACE {

struct IntegrityIssue {
    ErrorCode code = ErrorCode::Corrupted; // Corrupted · ChecksumMismatch · IoError ...
    u64 pageId = 0;                        // 관련 페이지 (없으면 0)
    std::string collection;                // 관련 컬렉션 (없으면 빈 문자열, 카탈로그는 "<catalog>")
    std::string message;
};

struct VerifyOptions {
    bool checkPageAccounting = true; // 모든 페이지의 소속 (누수 · 이중 참조) 검사
    bool readValues = true;          // Overflow 사슬 · 압축 값을 끝까지 읽어 본다
    u64 maxIssues = 100;             // 이만큼 모이면 멈춘다
};

struct IntegrityReport {
    bool ok = true;
    std::vector<IntegrityIssue> issues;
    u64 pagesChecked = 0;
    u64 recordsChecked = 0;
    u64 collectionsChecked = 0;
    u64 freePages = 0;
    u64 unreferencedPages = 0; // 어디에도 속하지 않는 페이지 (누수 — 데이터 손실은 아니다)
};

struct CacheStatistics {
    u64 capacityPages = 0;
    u64 cachedPages = 0;
    u64 dirtyPages = 0;
    u64 hits = 0;
    u64 misses = 0;
    u64 evictions = 0;
    u64 dirtyEvictions = 0; // 체크포인트 전에 데이터 파일로 내보낸 커밋된 페이지
    [[nodiscard]] double hitRate() const noexcept {
        const u64 total = hits + misses;
        return total == 0 ? 0.0 : static_cast<double>(hits) / static_cast<double>(total);
    }
};

struct CollectionStatistics {
    std::string name;
    u64 id = 0;
    u64 recordCount = 0;
    u32 treeHeight = 0;
    u64 leafPages = 0;
    u64 internalPages = 0;
    u64 overflowPages = 0;
    u64 keyBytes = 0;
    u64 storedValueBytes = 0; // 압축 후 저장된 값 바이트
};

} // namespace datoryta
