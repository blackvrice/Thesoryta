#include <thesoryta/core/ContentHash.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

ContentHash ContentHash::of(std::span<const u8> data) noexcept {
    return ContentHash{axiontela::sha256(data)};
}

ContentHash ContentHash::of(std::string_view data) noexcept {
    return ContentHash{axiontela::sha256(data)};
}

Result<ContentHash> ContentHash::parse(std::string_view hex) {
    if (hex.size() != 64) {
        return makeError(ErrorCode::ParseError, "content hash must be 64 hex digits", std::string(hex));
    }
    ContentHash h;
    for (usize i = 0; i < 32; ++i) {
        u8 byte = 0;
        for (usize k = 0; k < 2; ++k) {
            const char c = hex[i * 2 + k];
            u8 d = 0;
            if (c >= '0' && c <= '9') {
                d = static_cast<u8>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                d = static_cast<u8>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                d = static_cast<u8>(c - 'A' + 10);
            } else {
                return makeError(ErrorCode::ParseError, "content hash contains a non-hex character", std::string(hex));
            }
            byte = static_cast<u8>((byte << 4) | d);
        }
        h.bytes[i] = byte;
    }
    return h;
}

std::string ContentHash::toString() const {
    return axiontela::toHex(bytes);
}

bool ContentHash::isZero() const noexcept {
    for (const u8 b : bytes) {
        if (b != 0) {
            return false;
        }
    }
    return true;
}

u64 ContentHash::prefix64() const noexcept {
    u64 v = 0;
    for (usize i = 0; i < 8; ++i) {
        v = (v << 8) | bytes[i];
    }
    return v;
}

void ContentHasher::updateField(std::string_view data) noexcept {
    updateU64(static_cast<u64>(data.size()));
    m_sha.update(data);
}

void ContentHasher::updateU64(u64 v) noexcept {
    u8 le[8];
    for (int i = 0; i < 8; ++i) {
        le[i] = static_cast<u8>(v >> (8 * i));
    }
    m_sha.update(std::span<const u8>(le, 8));
}

ContentHash ContentHasher::finish() noexcept {
    return ContentHash{m_sha.finish()};
}

} // namespace thesoryta
