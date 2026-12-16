#pragma once
// OS 네이티브 파일 감시 백엔드 내부 인터페이스 (향후 Axiontela IO 모듈로 승격 가능한 구조).

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace detail {

struct NativeWatchEvent {
    std::string relativePath; // '/' 구분 UTF-8 상대 경로
    bool overflow = false;
};

class INativeWatchBackend {
public:
    virtual ~INativeWatchBackend() = default;
    // timeout 동안 OS 알림을 기다린다. cancel() 호출 시 즉시 깨어나 false 반환.
    virtual bool waitEvents(std::chrono::milliseconds timeout, std::vector<NativeWatchEvent>& out) = 0;
    virtual void cancel() = 0;
};

// 플랫폼 네이티브 백엔드를 생성한다. 지원하지 않거나 열기 실패 시 nullptr (Polling 대체).
[[nodiscard]] std::unique_ptr<INativeWatchBackend> createNativeWatchBackend(const std::filesystem::path& root,
                                                                            bool recursive);

} // namespace detail

} // namespace thesoryta
