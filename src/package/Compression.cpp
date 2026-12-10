#include <thesoryta/package/Compression.hpp>

#include <cstring>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

class NoneCodec final : public ICompressionCodec {
public:
    [[nodiscard]] u8 id() const noexcept override { return codec_ids::kNone; }
    [[nodiscard]] std::string_view name() const noexcept override { return "none"; }
    [[nodiscard]] Result<std::vector<u8>> compress(std::span<const u8> raw, int) const override {
        return std::vector<u8>(raw.begin(), raw.end());
    }
    [[nodiscard]] Result<void> decompress(std::span<const u8> stored, std::span<u8> dst) const override {
        if (stored.size() != dst.size()) {
            return makeError(ErrorCode::ValidationFailed, "uncompressed chunk size mismatch");
        }
        if (!dst.empty()) {
            std::memcpy(dst.data(), stored.data(), dst.size());
        }
        return {};
    }
};

} // namespace

CompressionRegistry CompressionRegistry::withBuiltins() {
    CompressionRegistry r;
    (void)r.add(std::make_shared<NoneCodec>());
    return r;
}

Result<void> CompressionRegistry::add(std::shared_ptr<const ICompressionCodec> codec) {
    if (!codec) {
        return makeError(ErrorCode::InvalidArgument, "codec is null");
    }
    auto& slot = m_codecs[codec->id()];
    if (slot) {
        return makeError(ErrorCode::AlreadyExists, "codec id is already registered", std::string(codec->name()));
    }
    slot = std::move(codec);
    return {};
}

const ICompressionCodec* CompressionRegistry::find(u8 id) const noexcept {
    return m_codecs[id].get();
}

std::string_view codecName(u8 id) noexcept {
    switch (id) {
    case codec_ids::kNone:
        return "none";
    case codec_ids::kLz4:
        return "lz4";
    case codec_ids::kZstd:
        return "zstd";
    case codec_ids::kDeflate:
        return "deflate";
    default:
        return id >= codec_ids::kUserFirst ? "user" : "reserved";
    }
}

} // namespace thesoryta
