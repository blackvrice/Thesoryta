#pragma once
// 압축 코덱 레지스트리 (Package). 압축 알고리즘을 직접 만들지 않는다 — 검증된 라이브러리 (LZ4 · Zstandard · zlib) 를
// 감싼 코덱을 등록해 쓴다. 기본 제공은 None (무압축) 하나다. 코덱 id 는 패키지 형식의 일부라 바꾸지 않는다:
//
//   0 None   1 LZ4 (block)   2 Zstandard (frame)   3 Deflate (raw)   128..255 사용자 정의
//
// 풀기는 언제나 "정확히 rawSize 바이트" 로 — 출력 버퍼 크기를 목차가 정하므로 압축 폭탄이 메모리를 부풀릴 수 없다
// (rawSize 자체는 SecurityLimits.maxChunkBytes 로 막는다).
//
//   auto codecs = CompressionRegistry::withBuiltins();
//   codecs.add(std::make_shared<MyZstdCodec>());      // 사용자 · 어댑터 코덱
//
// 스레드 안전: 코덱 구현은 compress · decompress 를 동시에 불러도 되게 만든다. 레지스트리는 등록이 끝난 뒤 읽기 전용으로 쓴다.

#include <array>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace codec_ids {
inline constexpr u8 kNone = 0;
inline constexpr u8 kLz4 = 1;
inline constexpr u8 kZstd = 2;
inline constexpr u8 kDeflate = 3;
inline constexpr u8 kUserFirst = 128;
} // namespace codec_ids

class ICompressionCodec {
public:
    virtual ~ICompressionCodec() = default;
    [[nodiscard]] virtual u8 id() const noexcept = 0;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    // level: 코덱 고유 (0 = 기본)
    [[nodiscard]] virtual Result<std::vector<u8>> compress(std::span<const u8> raw, int level) const = 0;
    // dst 크기 = 원래 크기. 정확히 그만큼 나오지 않으면 오류 (넘치게 쓰지 않는다)
    [[nodiscard]] virtual Result<void> decompress(std::span<const u8> stored, std::span<u8> dst) const = 0;
};

class CompressionRegistry {
public:
    [[nodiscard]] static CompressionRegistry withBuiltins();
    Result<void> add(std::shared_ptr<const ICompressionCodec> codec);
    [[nodiscard]] const ICompressionCodec* find(u8 id) const noexcept;

private:
    std::array<std::shared_ptr<const ICompressionCodec>, 256> m_codecs{};
};

[[nodiscard]] std::string_view codecName(u8 id) noexcept;

} // namespace thesoryta
