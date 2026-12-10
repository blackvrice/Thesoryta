#pragma once
// 파생 데이터 캐시 키 (Cache). 수정 시각이 아니라 입력의 내용으로 만든다 — 같은 입력 = 같은 키, 어느 입력이 바뀌어도
// 다른 키. docs/ARCHITECTURE.md 8.3.
//
//   auto key = CacheKeyBuilder("texture.bc7")
//                  .source(meta.contentHash)
//                  .settings(meta.importSettings)
//                  .importer("image", 3)
//                  .processor("bc7enc", 2)
//                  .platform("windows-x64")
//                  .format("bc7")
//                  .dependency(materialHash)
//                  .build();          // ContentHash — DiskCache 의 키
//
// 필드는 길이를 앞에 붙여 넣는다 (경계가 섞이지 않는다). dependency 는 순서와 무관하게 정렬해 넣는다.
// 스레드 안전: 값 타입 (빌더 하나를 여러 스레드가 같이 쓰지 않는다).

#include <string>
#include <string_view>
#include <vector>

#include <thesoryta/core/ContentHash.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

class CacheKeyBuilder {
public:
    // kind: 파생 데이터 종류 ("texture.bc7" · "mesh.optimized") — 종류가 다르면 키가 다르다
    explicit CacheKeyBuilder(std::string_view kind);

    CacheKeyBuilder& source(const ContentHash& h);
    CacheKeyBuilder& settings(std::string_view canonicalSettings);
    CacheKeyBuilder& importer(std::string_view name, u32 version);
    CacheKeyBuilder& processor(std::string_view name, u32 version);
    CacheKeyBuilder& platform(std::string_view target);
    CacheKeyBuilder& format(std::string_view targetFormat);
    CacheKeyBuilder& dependency(const ContentHash& h);
    CacheKeyBuilder& field(std::string_view name, std::string_view value); // 그 밖의 입력

    [[nodiscard]] ContentHash build() const;

private:
    std::vector<std::pair<std::string, std::string>> m_fields; // (이름, 값) — build 때 이름 순으로
    std::vector<ContentHash> m_dependencies;
};

} // namespace thesoryta
