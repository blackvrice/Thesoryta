#pragma once
// 파일 형식 판별 (Registry). 확장자 표 + 내용 (매직 바이트) 판별. 디코딩은 하지 않는다 — 어떤 로더 · 가져오기에 줄지
// 고르는 데만 쓴다. docs/ASSET-FORMAT.md 5장의 "지원 단계" 중 1 단계 (등록 · 메타데이터) 다.
//
//   auto t = thesoryta::detectFormat("png", header); // {.typeName = "image", .format = "png", .byContent = true}
//
// 내용 판별이 확장자와 다르면 내용을 믿는다 (잘못 붙은 확장자). 내용으로 알 수 없으면 확장자, 그것도 없으면 "binary".
// 스레드 안전: 함수만 (상태 없음).

#include <span>
#include <string>
#include <string_view>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct DetectedFormat {
    std::string typeName; // "image" · "audio" · "model" · "texture" · "font" · "shader" · "text" · "json" · …
    std::string format;   // "png" · "wav" · "glb" · … (모르면 확장자)
    bool byContent = false;
};

// 내용 판별에 필요한 앞부분 바이트 수
inline constexpr usize kFormatSniffBytes = 64;

[[nodiscard]] DetectedFormat detectFormat(std::string_view extension, std::span<const u8> header);
// 확장자만 (소문자, 점 없이)
[[nodiscard]] std::string_view typeForExtension(std::string_view extension) noexcept;
// 이미 압축된 형식인가 (패키지가 다시 압축하지 않는다 — PNG · JPEG · OGG · MP4 · KTX2(supercompressed) …)
[[nodiscard]] bool isPrecompressedFormat(std::string_view format) noexcept;

} // namespace thesoryta
