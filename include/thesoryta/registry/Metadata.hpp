#pragma once
// 에셋 메타데이터 (Registry). docs/ASSET-FORMAT.md.
//
// 공통 필드 (AssetMetadata) + 종류별 확장 속성 (properties). 모든 종류에 같은 필드를 강제하지 않는다 —
// 이미지 · 오디오 · 모델 같은 종류별 정보는 이름 공간이 붙은 속성 ("image.width") 으로 저장하고, 타입이 있는 보기
// (ImageMetadata · AudioMetadata · ModelMetadata …) 가 읽고 쓴다. 사용자 종류는 자기 이름 공간을 쓴다 ("mygame.*").
//
//   AssetMetadata m;
//   m.id = AssetId::generate();
//   m.typeName = "texture";
//   m.virtualPath = "assets://textures/player.png";
//   ImageMetadata img{.width = 512, .height = 512, .channels = 4, .pixelFormat = "rgba8"};
//   img.writeTo(m.properties);
//   auto back = ImageMetadata::readFrom(m.properties); // width == 512
//
// 이진 형식 (encodeMetadata) 은 색인 파일 · 패키지 메타데이터 표가 같이 쓴다 — 바이트 규칙은 docs/ASSET-FORMAT.md 2장.
// 스레드 안전: 값 타입.

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <thesoryta/core/ContentHash.hpp>
#include <thesoryta/core/Ids.hpp>
#include <thesoryta/core/Limits.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

using PropertyValue = std::variant<bool, i64, f64, std::string, std::vector<u8>>;
// 키 순으로 정렬된 표 — 같은 메타데이터는 같은 바이트로 직렬화된다 (재현 가능한 빌드)
using PropertyMap = std::map<std::string, PropertyValue, std::less<>>;

enum class DependencyKind : u8 {
    Required = 0, // 없으면 로딩 실패. 먼저 로딩한다
    Optional = 1, // 없어도 된다. 있으면 먼저 로딩한다
    Soft = 2,     // 논리 참조만 — 로딩하지 않는다 (상호 참조 · 지연 로딩). 순환 검사에서 빠진다
};
[[nodiscard]] std::string_view dependencyKindName(DependencyKind kind) noexcept;

struct AssetDependency {
    AssetId id;
    DependencyKind kind = DependencyKind::Required;
    // 빌드 당시 의존 대상의 내용 해시 (의존 버전 검사 — 0 이면 보지 않는다)
    ContentHash expectedHash{};
    friend bool operator==(const AssetDependency&, const AssetDependency&) = default;
};

struct AssetMetadata {
    AssetId id;
    std::string name;        // 표시 이름 (기본: 파일 이름)
    std::string typeName;    // "texture" · "audio" · "mygame.dialogue"
    std::string sourcePath;  // 원본 파일 (프로젝트 기준 상대 경로 또는 OS 경로) — 없으면 빈 문자열
    std::string virtualPath; // "assets://textures/player.png" (정규화)
    ContentHash contentHash{};
    u64 fileSize = 0;
    i64 createdNs = 0;  // 유닉스 시간 ns (모르면 0)
    i64 modifiedNs = 0;
    i64 importedNs = 0;
    AssetVersion version{};
    std::string importer;      // "image" · "file"
    u32 importerVersion = 0;
    std::string importSettings; // 가져오기 설정 (정규형 텍스트 — 캐시 키에 들어간다)
    std::vector<AssetDependency> dependencies;
    std::vector<std::string> tags; // 정렬 · 겹침 없음 (normalize 가 맞춘다)
    std::string author;
    std::string license; // SPDX 식 권장
    std::string compression;
    std::string platform; // 빌드 대상 ("" = 모든 플랫폼)
    PropertyMap properties;

    [[nodiscard]] AssetTypeId type() const noexcept { return AssetTypeId::of(typeName); }
    // tags 정렬 · 중복 제거
    void normalize();
    friend bool operator==(const AssetMetadata&, const AssetMetadata&) = default;
};

// 모양 검사: id 유효, 태그 [a-z0-9_.-] 1~64, 개수 · 크기 한계, 속성 키 비어 있지 않음, 자기 자신 의존 금지
[[nodiscard]] Result<void> validateMetadata(const AssetMetadata& m, const SecurityLimits& limits = defaultLimits());

// 이진 직렬화 (LEB128 · 리틀 엔디언, Axiontela ByteWriter). 형식 버전 1
void encodeMetadata(const AssetMetadata& m, std::vector<u8>& out);
[[nodiscard]] Result<AssetMetadata> decodeMetadata(std::span<const u8> bytes, const SecurityLimits& limits = defaultLimits());

// 사이드카 텍스트 (<원본>.tmeta) — 버전 관리용, 사람이 읽고 diff 가 작다. docs/ASSET-FORMAT.md 3장
[[nodiscard]] std::string writeSidecar(const AssetMetadata& m);
[[nodiscard]] Result<AssetMetadata> parseSidecar(std::string_view text, const SecurityLimits& limits = defaultLimits());

// --- 종류별 메타데이터 보기 ----------------------------------------------------
// readFrom 은 없는 키를 기본값으로 둔다. writeTo 는 기본값이 아닌 필드만 쓴다.

struct ImageMetadata {
    u32 width = 0;
    u32 height = 0;
    u32 channels = 0;
    std::string pixelFormat; // "rgba8" · "rgb16f" …
    std::string colorSpace;  // "srgb" · "linear"
    std::string alphaMode{};   // "straight" · "premultiplied" · "none"
    u32 mipCount = 0;
    static ImageMetadata readFrom(const PropertyMap& p);
    void writeTo(PropertyMap& p) const;
};

struct AudioMetadata {
    u32 sampleRate = 0;
    u32 channels = 0;
    f64 durationSeconds = 0;
    std::string codec;
    u32 bitrate = 0;
    static AudioMetadata readFrom(const PropertyMap& p);
    void writeTo(PropertyMap& p) const;
};

struct ModelMetadata {
    u64 vertexCount = 0;
    u64 indexCount = 0;
    u32 meshCount = 0;
    u32 materialCount = 0;
    u32 boneCount = 0;
    f64 boundsMin[3] = {0, 0, 0};
    f64 boundsMax[3] = {0, 0, 0};
    std::string coordinateSystem; // "y-up-right-handed" …
    f64 unitScale = 0;            // 1 단위 = ? 미터 (0 = 모름)
    static ModelMetadata readFrom(const PropertyMap& p);
    void writeTo(PropertyMap& p) const;
};

// 그 밖의 종류 (셰이더 · 문서 · 동영상 · 데이터셋 · AI 모델) 는 값 하나짜리라 이름만 정해 둔다
namespace property_keys {
inline constexpr std::string_view kShaderStage = "shader.stage";
inline constexpr std::string_view kDocumentType = "document.type";
inline constexpr std::string_view kVideoDuration = "video.duration";
inline constexpr std::string_view kDatasetSchema = "dataset.schema";
inline constexpr std::string_view kModelArchitecture = "ai.architecture";
} // namespace property_keys

// 속성 읽기 도우미 (타입이 다르면 nullopt)
[[nodiscard]] std::optional<i64> propertyInt(const PropertyMap& p, std::string_view key);
[[nodiscard]] std::optional<f64> propertyFloat(const PropertyMap& p, std::string_view key);
[[nodiscard]] std::optional<std::string_view> propertyString(const PropertyMap& p, std::string_view key);
[[nodiscard]] std::optional<bool> propertyBool(const PropertyMap& p, std::string_view key);

} // namespace thesoryta
