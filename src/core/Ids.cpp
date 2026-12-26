#include <thesoryta/core/Ids.hpp>

#include <span>

#include <axiontela/utility/Sha256.hpp>
#include <axiontela/utility/Uuid.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::detail {

namespace {

constexpr char kHex[] = "0123456789abcdef";

int hexValue(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

Id128Value fromBytes(const u8* b) noexcept {
    Id128Value v;
    for (int i = 0; i < 8; ++i) {
        v.hi = (v.hi << 8) | b[i];
        v.lo = (v.lo << 8) | b[8 + i];
    }
    return v;
}

} // namespace

Id128Value randomId128() {
    for (;;) {
        const axiontela::Uuid u = axiontela::Uuid::generateV4();
        const Id128Value v = fromBytes(u.bytes.data());
        if (v.hi != 0 || v.lo != 0) {
            return v;
        }
    }
}

Result<Id128Value> parseId128(std::string_view text) {
    std::string digits;
    if (text.size() == 36) {
        // 8-4-4-4-12
        for (usize i = 0; i < text.size(); ++i) {
            const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
            if (dash != (text[i] == '-')) {
                return makeError(ErrorCode::ParseError, "malformed UUID", std::string(text));
            }
            if (!dash) {
                digits.push_back(text[i]);
            }
        }
    } else if (text.size() == 32) {
        digits.assign(text);
    } else {
        return makeError(ErrorCode::ParseError, "id must be 32 hex digits (or a hyphenated UUID)", std::string(text));
    }
    Id128Value v;
    for (usize i = 0; i < 32; ++i) {
        const int d = hexValue(digits[i]);
        if (d < 0) {
            return makeError(ErrorCode::ParseError, "id contains a non-hex character", std::string(text));
        }
        u64& word = i < 16 ? v.hi : v.lo;
        word = (word << 4) | static_cast<u64>(d);
    }
    if (v.hi == 0 && v.lo == 0) {
        return makeError(ErrorCode::InvalidArgument, "the nil id (all zeros) is not a valid id", std::string(text));
    }
    return v;
}

std::string id128ToHex(Id128Value v) {
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        out[static_cast<usize>(15 - i)] = kHex[(v.hi >> (4 * i)) & 0xF];
        out[static_cast<usize>(31 - i)] = kHex[(v.lo >> (4 * i)) & 0xF];
    }
    return out;
}

Id128Value hashId128(std::string_view domain, std::string_view text) noexcept {
    axiontela::Sha256 sha;
    sha.update(domain);
    const u8 zero = 0;
    sha.update(std::span<const u8>(&zero, 1));
    sha.update(text);
    const auto d = sha.finish();
    Id128Value v = fromBytes(d.data());
    if (v.hi == 0 && v.lo == 0) {
        v.lo = 1; // 2^-128 — 무효 id 와 겹치지 않게
    }
    return v;
}

} // namespace thesoryta::detail
