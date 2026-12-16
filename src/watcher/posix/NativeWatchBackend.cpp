#include "../NativeWatchBackend.hpp"

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace detail {

// POSIX(Linux/macOS) 환경: 검증된 폴링 백엔드로 안전하게 폴백한다.
// 향후 Linux inotify / macOS FSEvents 구현 및 플랫폼별 실행 검증을 통해 확장한다.
std::unique_ptr<INativeWatchBackend> createNativeWatchBackend(const std::filesystem::path&, bool) {
    return nullptr;
}

} // namespace detail

} // namespace thesoryta
