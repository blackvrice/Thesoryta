#pragma once
// Thesoryta <-> Compressoryta 압축 코덱 어댑터 (선택적 헤더 전용 어댑터).
//
// Compressoryta 의 LZ4 Block / Zstandard / Raw DEFLATE 코덱을 Thesoryta CompressionRegistry 에 등록한다.
//   auto codecs = thesoryta::CompressionRegistry::withBuiltins();
//   thesoryta::adapters::registerCompressorytaCodecs(codecs);
//
// 스레드 안전: Compressoryta 메모리 API 는 상태 없는 순수 호출이므로 다중 스레드 동시 호출이 안전하다.

#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <compressoryta/Compressoryta.hpp>
#include <thesoryta/package/Compression.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::adapters {

class CompressorytaCodec final : public ICompressionCodec {
public:
    CompressorytaCodec(u8 codecId, std::string_view codecName, compressoryta::CompressionFormat fmt) noexcept
        : m_id(codecId), m_name(codecName), m_format(fmt) {}

    [[nodiscard]] u8 id() const noexcept override { return m_id; }
    [[nodiscard]] std::string_view name() const noexcept override { return m_name; }

    [[nodiscard]] Result<std::vector<u8>> compress(std::span<const u8> raw, int level) const override {
        compressoryta::CompressionOptions opts{};
        opts.format = m_format;
        if (level != 0) {
            opts.level = level;
        }
        const std::span<const std::byte> inBytes{reinterpret_cast<const std::byte*>(raw.data()), raw.size()};
        auto res = compressoryta::compress(inBytes, opts);
        if (!res) {
            return std::unexpected(makeError(ErrorCode::IoError, "CompressorytaCodec: compression failed"));
        }
        std::vector<u8> out(res->size());
        if (!out.empty()) {
            std::memcpy(out.data(), res->data(), out.size());
        }
        return out;
    }

    [[nodiscard]] Result<void> decompress(std::span<const u8> stored, std::span<u8> dst) const override {
        compressoryta::DecompressionOptions opts{};
        opts.format = m_format;
        opts.expectedSize = static_cast<compressoryta::u64>(dst.size());
        opts.limits.maxOutputSize = dst.size() > 0 ? dst.size() : 1u;
        const std::span<const std::byte> inBytes{reinterpret_cast<const std::byte*>(stored.data()), stored.size()};
        const std::span<std::byte> outBytes{reinterpret_cast<std::byte*>(dst.data()), dst.size()};
        auto res = compressoryta::decompress(inBytes, outBytes, opts);
        if (!res) {
            return std::unexpected(makeError(ErrorCode::IoError, "CompressorytaCodec: decompression failed"));
        }
        if (res->outputSize != dst.size()) {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "CompressorytaCodec: decompressed size mismatch"));
        }
        return {};
    }

private:
    u8 m_id;
    std::string_view m_name;
    compressoryta::CompressionFormat m_format;
};

// 표준 코덱 ID (kLz4=1, kZstd=2, kDeflate=3) 를 한 번에 등록한다.
[[nodiscard]] inline Result<void> registerCompressorytaCodecs(CompressionRegistry& registry) {
    if (auto r = registry.add(std::make_shared<CompressorytaCodec>(
            codec_ids::kLz4, "lz4-block", compressoryta::CompressionFormat::Lz4Block));
        !r) {
        return r;
    }
    if (auto r = registry.add(std::make_shared<CompressorytaCodec>(
            codec_ids::kZstd, "zstd", compressoryta::CompressionFormat::Zstd));
        !r) {
        return r;
    }
    if (auto r = registry.add(std::make_shared<CompressorytaCodec>(
            codec_ids::kDeflate, "deflate-raw", compressoryta::CompressionFormat::DeflateRaw));
        !r) {
        return r;
    }
    return {};
}

} // namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::adapters
