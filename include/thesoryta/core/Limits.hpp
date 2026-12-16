#pragma once
// 보안 한계 (Core). 신뢰할 수 없는 에셋 · 패키지 · 사용자 제작 콘텐츠를 다룰 때 모든 모듈이 같은 표를 본다.
// 기본값은 "보통 게임 · 도구 프로젝트가 걸리지 않는 크기" 다 — 더 큰 데이터 (과학 데이터 · AI 모델) 는 올려 쓴다.
//
//   thesoryta::SecurityLimits limits;
//   limits.maxFileBytes = 8ull << 30; // 8 GiB 모델 파일
//
// 값 타입 — 스레드 안전 규칙은 Types.hpp 와 같다.

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct SecurityLimits {
    u64 maxFileBytes = u64{4} << 30;          // 파일 하나 (원본 · 패키지 안 에셋)
    u64 maxPackageBytes = u64{64} << 30;      // .tpack 하나
    u64 maxDecompressedBytes = u64{4} << 30;  // 에셋 하나를 풀었을 때 (압축 폭탄 방지)
    u64 maxTocBytes = u64{256} << 20;         // 패키지 목차
    u32 maxEntries = 4'000'000;               // 패키지 · 색인의 에셋 수
    u32 maxChunkBytes = 16u << 20;            // 청크 하나 (풀었을 때)
    u32 maxPathBytes = 1024;                  // 가상 경로 (UTF-8 바이트)
    u32 maxPathDepth = 64;                    // 경로 단계 수
    u32 maxDependencyDepth = 256;             // 의존 사슬 깊이
    u32 maxDependenciesPerAsset = 4096;
    u32 maxTags = 64;                         // 에셋 하나의 태그
    u32 maxPropertyBytes = 1u << 20;          // 메타데이터 속성 값 하나
    u32 maxConcurrentLoads = 64;              // 동시에 진행하는 로딩 요청
    u64 maxImagePixels = u64{16384} * 16384;  // 이미지 로더가 지켜야 할 상한 (어댑터가 본다)
    u64 maxMeshVertices = u64{1} << 28;       // 메시 로더가 지켜야 할 상한 (어댑터가 본다)
};

using AssetLimits = SecurityLimits;

// 에셋 메모리 예산 설정 (캐시/매니저 메모리 예산과 프로세스 전체 메모리를 구분해 관리한다)
struct MemoryBudget {
    u64 maxBytes = 0;       // 0 = 무제한
    u64 softLimitBytes = 0; // 0 = maxBytes 의 85% 를 권장 경고선으로 사용
};

// 비동기 로딩 큐 및 동시 실행 예산 설정
struct LoadingBudget {
    u32 maxConcurrentLoads = 8;
    u32 maxQueuedRequests = 65536; // 0 = 무제한
    u64 maxPendingBytes = 0;       // 0 = 무제한
};

[[nodiscard]] inline const SecurityLimits& defaultLimits() noexcept {
    static const SecurityLimits limits{};
    return limits;
}

} // namespace thesoryta
