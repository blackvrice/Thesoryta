#pragma once
// 선택적 Serivexa 어댑터 (Thesoryta::SerivexaAdapter) — JSON 메타데이터 직렬화 · 역직렬화 ·
// Sandbox .meta 호환 · 스키마 마이그레이션 · 결정론적 메타데이터 해시.
//
// Thesoryta Core 는 Serivexa 에 의존하지 않는다. 이 헤더와 타깃은 명시적으로 활성화한 소비자만 연결한다.

#include <string>
#include <string_view>

#include <thesoryta/core/ContentHash.hpp>
#include <thesoryta/core/Limits.hpp>
#include <thesoryta/registry/Metadata.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::serivexa_adapter {

inline constexpr u32 kMetadataJsonSchemaVersion = 2;

struct JsonExportOptions {
    bool pretty = true;
    bool sortKeys = true;
    bool includeEmptyFields = false;
};

// AssetMetadata 를 결정론적 JSON (schemaVersion = 2) 으로 내보낸다
[[nodiscard]] Result<std::string> exportMetadataJson(const AssetMetadata& meta, JsonExportOptions options = {});

// JSON 메타데이터를 읽어 AssetMetadata 로 복원한다.
// - schemaVersion 1/2 자동 마이그레이션
// - Sandbox 레거시 .meta 필드 (guid / asset_id / asset_type / source / virtual_path) 호환
// - validateMetadata() 필드 검증 포함
[[nodiscard]] Result<AssetMetadata> importMetadataJson(std::string_view jsonText,
                                                       const SecurityLimits& limits = defaultLimits());

// 정규화된 결정론적 JSON 표현에 대한 SHA-256 해시 (메타데이터 변경 감지 · 캐시 키용)
[[nodiscard]] Result<ContentHash> deterministicMetadataHash(const AssetMetadata& meta);

} // namespace thesoryta::serivexa_adapter
