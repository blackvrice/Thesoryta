#pragma once
// 내용 해시 (Core). SHA-256 (Axiontela utility/Sha256) — 무결성 확인 · 중복 제거 · 캐시 키.
//
// 주의: SHA-256 이 같다 = 바이트가 같다 (충돌 저항). 누가 만들었는지 (배포자 신원) 는 알려 주지 않는다 — 그건 디지털
// 서명의 일이다 (docs/SECURITY.md). 패키지 · 패치의 무결성 검증에만 쓴다.
//
//   auto h = thesoryta::ContentHash::of(bytes);
//   thesoryta::ContentHasher hasher; hasher.update(part1); hasher.update(part2); auto h2 = hasher.finish();
//   std::string hex = h.toString();          // 64 글자 소문자
//
// 스레드 안전: ContentHash 는 값 타입. ContentHasher 하나를 여러 스레드가 같이 쓰지 않는다.

#include <array>
#include <compare>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include <axiontela/utility/Sha256.hpp>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct ContentHash {
    std::array<u8, 32> bytes{};

    [[nodiscard]] static ContentHash of(std::span<const u8> data) noexcept;
    [[nodiscard]] static ContentHash of(std::string_view data) noexcept;
    // 64 글자 16 진수 (대소문자 모두)
    [[nodiscard]] static Result<ContentHash> parse(std::string_view hex);
    [[nodiscard]] std::string toString() const;
    [[nodiscard]] bool isZero() const noexcept;
    // 앞 8 바이트 (해시 표 · 짧은 표시용)
    [[nodiscard]] u64 prefix64() const noexcept;

    friend bool operator==(const ContentHash&, const ContentHash&) noexcept = default;
    friend auto operator<=>(const ContentHash&, const ContentHash&) noexcept = default;
};

class ContentHasher {
public:
    void update(std::span<const u8> data) noexcept { m_sha.update(data); }
    void update(std::string_view data) noexcept { m_sha.update(data); }
    // 길이를 앞에 붙여 넣는다 — 필드를 이어 붙여도 경계가 섞이지 않는다 (캐시 키)
    void updateField(std::string_view data) noexcept;
    void updateU64(u64 v) noexcept;
    [[nodiscard]] ContentHash finish() noexcept;

private:
    axiontela::Sha256 m_sha;
};

} // namespace thesoryta

template <>
struct std::hash<thesoryta::ContentHash> {
    std::size_t operator()(const thesoryta::ContentHash& h) const noexcept { return static_cast<std::size_t>(h.prefix64()); }
};
