#pragma once
// .tpack 바이트 규칙의 구현 세부 (Package 모듈 내부). 공개 설명: docs/PACKAGE-FORMAT.md.

#include <array>
#include <cstring>
#include <span>

#include <thesoryta/package/Package.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::detail {

inline constexpr std::array<u8, 8> kPackageMagic = {'T', 'P', 'A', 'C', 'K', 0, '\r', '\n'};
inline constexpr u32 kMinChunkBytes = 1024;
inline constexpr u8 kEntryFlagRemoved = 0x01;
inline constexpr u32 kHeaderFlagSigned = 0x01; // 예약 (v1 은 쓰지 않는다 — 있으면 Unsupported)
inline constexpr u64 kMaxEntryMetadataBytes = 4ull * 1024 * 1024;
// 목차 레코드의 최소 크기 — 개수 필드가 남은 바이트보다 클 수 없게 (거대한 reserve 방지)
inline constexpr u64 kMinChunkRecordBytes = 1 + 1 + 1 + 1 + 32;
inline constexpr u64 kMinEntryRecordBytes = 16 + 1 + 1 + 1 + 32 + 1 + 1 + 1;

// 압축 청크의 저장 크기 상한 (raw 보다 약간 클 수 있는 코덱 여유). 빌더는 raw 보다 작을 때만 압축 청크를 쓴다
[[nodiscard]] constexpr u64 maxStoredFor(u64 raw) noexcept {
    return raw + raw / 16 + 1024;
}

struct PackageHeader {
    u16 major = kPackageFormatMajor;
    u16 minor = kPackageFormatMinor;
    u64 tocOffset = 0;
    u64 tocBytes = 0;
    ContentHash tocHash;
    PackageId id;
    u32 flags = 0;
    PackageKind kind = PackageKind::Base;
    u64 dataOffset = kPackageHeaderBytes;
    u64 dataBytes = 0;
};

inline void putLe(u8* p, u64 v, int bytes) noexcept {
    for (int i = 0; i < bytes; ++i) {
        p[i] = static_cast<u8>(v >> (8 * i));
    }
}

[[nodiscard]] inline u64 getLe(const u8* p, int bytes) noexcept {
    u64 v = 0;
    for (int i = 0; i < bytes; ++i) {
        v |= static_cast<u64>(p[i]) << (8 * i);
    }
    return v;
}

[[nodiscard]] inline std::array<u8, kPackageHeaderBytes> encodeHeader(const PackageHeader& h) noexcept {
    std::array<u8, kPackageHeaderBytes> b{};
    std::memcpy(b.data(), kPackageMagic.data(), 8);
    putLe(&b[8], h.major, 2);
    putLe(&b[10], h.minor, 2);
    putLe(&b[12], kPackageHeaderBytes, 4);
    putLe(&b[16], h.tocOffset, 8);
    putLe(&b[24], h.tocBytes, 8);
    std::memcpy(&b[32], h.tocHash.bytes.data(), 32);
    putLe(&b[64], h.id.value.hi, 8);
    putLe(&b[72], h.id.value.lo, 8);
    putLe(&b[80], h.flags, 4);
    putLe(&b[84], static_cast<u32>(h.kind), 4);
    putLe(&b[88], h.dataOffset, 8);
    putLe(&b[96], h.dataBytes, 8);
    return b; // 104..127 예약 (0)
}

[[nodiscard]] inline Result<PackageHeader> decodeHeader(std::span<const u8, kPackageHeaderBytes> b) {
    if (std::memcmp(b.data(), kPackageMagic.data(), 8) != 0) {
        return makeError(ErrorCode::ParseError, "package: not a .tpack file (bad magic)");
    }
    PackageHeader h;
    h.major = static_cast<u16>(getLe(&b[8], 2));
    h.minor = static_cast<u16>(getLe(&b[10], 2));
    if (h.major != kPackageFormatMajor) {
        return makeError(ErrorCode::VersionMismatch, "package: format " + std::to_string(h.major) + "." +
                                                         std::to_string(h.minor) + " is not supported (reader: " +
                                                         std::to_string(kPackageFormatMajor) + ".x)");
    }
    if (h.minor > kPackageFormatMinor) {
        return makeError(ErrorCode::VersionMismatch, "package: format minor " + std::to_string(h.minor) +
                                                         " is newer than this reader understands");
    }
    if (getLe(&b[12], 4) != kPackageHeaderBytes) {
        return makeError(ErrorCode::ValidationFailed, "package: unexpected header size");
    }
    h.tocOffset = getLe(&b[16], 8);
    h.tocBytes = getLe(&b[24], 8);
    std::memcpy(h.tocHash.bytes.data(), &b[32], 32);
    h.id = PackageId{Id128<PackageIdTag>::fromParts(getLe(&b[64], 8), getLe(&b[72], 8))};
    h.flags = static_cast<u32>(getLe(&b[80], 4));
    const u32 kind = static_cast<u32>(getLe(&b[84], 4));
    h.dataOffset = getLe(&b[88], 8);
    h.dataBytes = getLe(&b[96], 8);
    if ((h.flags & kHeaderFlagSigned) != 0) {
        return makeError(ErrorCode::Unsupported, "package: signed packages are not supported in format 1.0");
    }
    if (h.flags != 0) {
        return makeError(ErrorCode::ValidationFailed, "package: unknown header flags");
    }
    if (kind > static_cast<u32>(PackageKind::Dlc)) {
        return makeError(ErrorCode::ValidationFailed, "package: unknown package kind");
    }
    h.kind = static_cast<PackageKind>(kind);
    for (usize i = 104; i < kPackageHeaderBytes; ++i) {
        if (b[i] != 0) {
            return makeError(ErrorCode::ValidationFailed, "package: reserved header bytes are not zero");
        }
    }
    return h;
}

} // namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::detail
