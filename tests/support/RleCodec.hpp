#pragma once

#include <algorithm>
// 시험 전용 코덱 — 바이트 런 길이 부호화 (run, byte) 쌍. 실제 배포용이 아니다: 압축 경로 (코덱 레지스트리 ·
// 청크별 압축 · 이득 없으면 무압축 · 깨진 압축 데이터 거절) 를 외부 라이브러리 없이 시험하려고 둔다.
#include <thesoryta/package/Compression.hpp>

namespace thesoryta::test {

inline constexpr u8 kRleCodecId = 200; // 사용자 코덱 범위 (>= 128)

class RleCodec final : public ICompressionCodec {
public:
    [[nodiscard]] u8 id() const noexcept override { return kRleCodecId; }
    [[nodiscard]] std::string_view name() const noexcept override { return "test-rle"; }
    [[nodiscard]] Result<std::vector<u8>> compress(std::span<const u8> raw, int) const override {
        std::vector<u8> out;
        for (usize i = 0; i < raw.size();) {
            usize run = 1;
            while (i + run < raw.size() && raw[i + run] == raw[i] && run < 255) {
                ++run;
            }
            out.push_back(static_cast<u8>(run));
            out.push_back(raw[i]);
            i += run;
        }
        return out;
    }
    [[nodiscard]] Result<void> decompress(std::span<const u8> stored, std::span<u8> dst) const override {
        if (stored.size() % 2 != 0) {
            return makeError(ErrorCode::ParseError, "rle: odd length");
        }
        usize at = 0;
        for (usize i = 0; i < stored.size(); i += 2) {
            const usize run = stored[i];
            if (run == 0 || run > dst.size() - at) {
                return makeError(ErrorCode::ParseError, "rle: run overflows the output");
            }
            std::fill_n(dst.begin() + static_cast<std::ptrdiff_t>(at), run, stored[i + 1]);
            at += run;
        }
        if (at != dst.size()) {
            return makeError(ErrorCode::ParseError, "rle: output is short");
        }
        return {};
    }
};

inline std::shared_ptr<const CompressionRegistry> codecsWithRle() {
    auto r = std::make_shared<CompressionRegistry>(CompressionRegistry::withBuiltins());
    (void)r->add(std::make_shared<RleCodec>());
    return r;
}

} // namespace thesoryta::test
