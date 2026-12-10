#pragma once
// 넘침 검사 산술 (Core). 신뢰할 수 없는 크기 · 오프셋 (패키지 · 색인 파일) 을 더하고 곱할 때 쓴다.
//
//   u64 end = 0;
//   if (!thesoryta::checkedAdd(offset, size, end) || end > fileSize) return makeError(...);

#include <limits>
#include <type_traits>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

template <class T>
    requires std::is_unsigned_v<T>
[[nodiscard]] constexpr bool checkedAdd(T a, T b, T& out) noexcept {
    if (a > std::numeric_limits<T>::max() - b) {
        return false;
    }
    out = static_cast<T>(a + b);
    return true;
}

template <class T>
    requires std::is_unsigned_v<T>
[[nodiscard]] constexpr bool checkedMul(T a, T b, T& out) noexcept {
    if (a != 0 && b > std::numeric_limits<T>::max() / a) {
        return false;
    }
    out = static_cast<T>(a * b);
    return true;
}

// [offset, offset + size) 가 [0, total) 안에 있는가 (넘침 포함)
[[nodiscard]] constexpr bool rangeWithin(u64 offset, u64 size, u64 total) noexcept {
    u64 end = 0;
    return checkedAdd(offset, size, end) && end <= total;
}

} // namespace thesoryta
