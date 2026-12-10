#pragma once
// 식별자 (Core). docs/ARCHITECTURE.md 3장 "식별 체계".
//
//   AssetId      128 비트 논리 식별자. 경로와 분리 — 파일을 옮기거나 이름을 바꿔도 그대로다 (사이드카 메타가 들고 다닌다).
//                문자열 형식 = 32 글자 소문자 16 진수 — Sandbox(Genesyra) .meta 의 "id" 와 같은 형식이라 그대로 읽힌다.
//   PackageId    패키지 (.tpack) 식별자. AssetId 와 같은 128 비트 형식이지만 섞이지 않는 다른 타입.
//   AssetTypeId  에셋 종류 이름 ("texture" · "audio.clip" …) 의 FNV-1a 64 — 컴파일 타임 상수로도 만든다.
//   AssetVersion 같은 AssetId 의 내용이 바뀔 때마다 오르는 번호 (가져오기 · Hot Reload).
//
//   auto id   = thesoryta::AssetId::generate();                         // 새 에셋 (무작위 128 비트)
//   auto same = thesoryta::AssetId::parse("e7f8e1742d90ef993b1652f8097d76f7");
//   auto det  = thesoryta::AssetId::fromPath("assets://textures/a.png"); // 사이드카가 없는 파일의 결정적 id
//   constexpr auto kTexture = thesoryta::AssetTypeId::of("texture");
//
// 스레드 안전: 값 타입. generate() 는 어느 스레드에서 불러도 된다.

#include <compare>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

#include <axiontela/utility/Fnv1a.hpp>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace detail {
// 128 비트 값 — hi 가 16 진수 문자열의 앞 16 글자다
struct Id128Value {
    u64 hi = 0;
    u64 lo = 0;
    friend constexpr bool operator==(const Id128Value&, const Id128Value&) noexcept = default;
    friend constexpr auto operator<=>(const Id128Value&, const Id128Value&) noexcept = default;
};
[[nodiscard]] Id128Value randomId128();
[[nodiscard]] Result<Id128Value> parseId128(std::string_view text);
[[nodiscard]] std::string id128ToHex(Id128Value v);
[[nodiscard]] Id128Value hashId128(std::string_view domain, std::string_view text) noexcept;
} // namespace detail

template <class Tag>
struct Id128 {
    detail::Id128Value value{};

    [[nodiscard]] constexpr bool valid() const noexcept { return value.hi != 0 || value.lo != 0; }
    [[nodiscard]] constexpr u64 high() const noexcept { return value.hi; }
    [[nodiscard]] constexpr u64 low() const noexcept { return value.lo; }
    [[nodiscard]] static constexpr Id128 fromParts(u64 hi, u64 lo) noexcept { return Id128{{hi, lo}}; }
    [[nodiscard]] static Id128 generate() { return Id128{detail::randomId128()}; }
    // 32 글자 16 진수 (대소문자 모두) 또는 하이픈이 있는 UUID 형식 (8-4-4-4-12). 0 (무효 id) 은 거절한다
    [[nodiscard]] static Result<Id128> parse(std::string_view text) {
        auto v = detail::parseId128(text);
        if (!v) {
            return std::unexpected(v.error());
        }
        return Id128{*v};
    }
    [[nodiscard]] std::string toString() const { return detail::id128ToHex(value); }

    friend constexpr bool operator==(const Id128&, const Id128&) noexcept = default;
    friend constexpr auto operator<=>(const Id128&, const Id128&) noexcept = default;
};

struct AssetIdTag;
struct PackageIdTag;

struct AssetId : Id128<AssetIdTag> {
    constexpr AssetId() noexcept = default;
    constexpr AssetId(const Id128<AssetIdTag>& v) noexcept : Id128<AssetIdTag>(v) {} // NOLINT(google-explicit-constructor)
    // 사이드카 메타가 없는 파일의 결정적 id: SHA-256("thesoryta.asset.path\0" + 정규화한 가상 경로) 의 앞 128 비트.
    // 같은 경로는 어느 기계 · 실행에서도 같은 id. 경로가 바뀌면 바뀐다 — 안정 id 가 필요하면 사이드카를 쓴다
    [[nodiscard]] static AssetId fromPath(std::string_view virtualPath) noexcept {
        return Id128<AssetIdTag>{detail::hashId128("thesoryta.asset.path", virtualPath)};
    }
    // 이름 공간 + 이름에서 결정적으로 만든 id (파생 에셋 · 하위 에셋 "model.glb#mesh0")
    [[nodiscard]] static AssetId fromName(std::string_view nameSpace, std::string_view name) noexcept {
        return Id128<AssetIdTag>{detail::hashId128(nameSpace, name)};
    }
};

struct PackageId : Id128<PackageIdTag> {
    constexpr PackageId() noexcept = default;
    constexpr PackageId(const Id128<PackageIdTag>& v) noexcept : Id128<PackageIdTag>(v) {} // NOLINT(google-explicit-constructor)
    [[nodiscard]] static PackageId fromName(std::string_view name) noexcept {
        return Id128<PackageIdTag>{detail::hashId128("thesoryta.package.name", name)};
    }
};

struct AssetTypeId {
    u64 value = 0;

    [[nodiscard]] static constexpr AssetTypeId of(std::string_view typeName) noexcept {
        return AssetTypeId{axiontela::fnv1a64(typeName)};
    }
    [[nodiscard]] constexpr bool valid() const noexcept { return value != 0; }
    friend constexpr bool operator==(const AssetTypeId&, const AssetTypeId&) noexcept = default;
    friend constexpr auto operator<=>(const AssetTypeId&, const AssetTypeId&) noexcept = default;
};

struct AssetVersion {
    u64 value = 0;
    [[nodiscard]] constexpr AssetVersion next() const noexcept { return AssetVersion{value + 1}; }
    friend constexpr bool operator==(const AssetVersion&, const AssetVersion&) noexcept = default;
    friend constexpr auto operator<=>(const AssetVersion&, const AssetVersion&) noexcept = default;
};

// 기본 제공 에셋 종류 이름. 사용자 종류는 아무 이름이나 쓴다 ("mygame.dialogue")
namespace asset_types {
inline constexpr std::string_view kBinary = "binary";
inline constexpr std::string_view kText = "text";
inline constexpr std::string_view kJson = "json";
inline constexpr std::string_view kXml = "xml";
inline constexpr std::string_view kImage = "image";
inline constexpr std::string_view kTexture = "texture";
inline constexpr std::string_view kMesh = "mesh";
inline constexpr std::string_view kModel = "model";
inline constexpr std::string_view kMaterial = "material";
inline constexpr std::string_view kShader = "shader";
inline constexpr std::string_view kAudio = "audio";
inline constexpr std::string_view kVideo = "video";
inline constexpr std::string_view kFont = "font";
inline constexpr std::string_view kAnimation = "animation";
inline constexpr std::string_view kSkeleton = "skeleton";
inline constexpr std::string_view kScene = "scene";
inline constexpr std::string_view kPrefab = "prefab";
inline constexpr std::string_view kPhysics = "physics";
inline constexpr std::string_view kDataset = "dataset";
inline constexpr std::string_view kAiModel = "ai.model";
inline constexpr std::string_view kDocument = "document";
} // namespace asset_types

} // namespace thesoryta

template <>
struct std::hash<thesoryta::AssetId> {
    std::size_t operator()(const thesoryta::AssetId& id) const noexcept {
        return static_cast<std::size_t>(id.value.hi ^ (id.value.lo * 0x9E3779B97F4A7C15ull));
    }
};
template <>
struct std::hash<thesoryta::PackageId> {
    std::size_t operator()(const thesoryta::PackageId& id) const noexcept {
        return static_cast<std::size_t>(id.value.hi ^ (id.value.lo * 0x9E3779B97F4A7C15ull));
    }
};
template <>
struct std::hash<thesoryta::AssetTypeId> {
    std::size_t operator()(const thesoryta::AssetTypeId& id) const noexcept { return static_cast<std::size_t>(id.value); }
};
