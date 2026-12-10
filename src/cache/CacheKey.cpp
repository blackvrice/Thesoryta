#include <thesoryta/cache/CacheKey.hpp>

#include <algorithm>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

CacheKeyBuilder::CacheKeyBuilder(std::string_view kind) {
    m_fields.emplace_back("kind", std::string(kind));
}

CacheKeyBuilder& CacheKeyBuilder::source(const ContentHash& h) {
    return field("source", h.toString());
}
CacheKeyBuilder& CacheKeyBuilder::settings(std::string_view canonicalSettings) {
    return field("settings", canonicalSettings);
}
CacheKeyBuilder& CacheKeyBuilder::importer(std::string_view name, u32 version) {
    return field("importer", std::string(name) + "@" + std::to_string(version));
}
CacheKeyBuilder& CacheKeyBuilder::processor(std::string_view name, u32 version) {
    return field("processor", std::string(name) + "@" + std::to_string(version));
}
CacheKeyBuilder& CacheKeyBuilder::platform(std::string_view target) {
    return field("platform", target);
}
CacheKeyBuilder& CacheKeyBuilder::format(std::string_view targetFormat) {
    return field("format", targetFormat);
}
CacheKeyBuilder& CacheKeyBuilder::dependency(const ContentHash& h) {
    m_dependencies.push_back(h);
    return *this;
}
CacheKeyBuilder& CacheKeyBuilder::field(std::string_view name, std::string_view value) {
    m_fields.emplace_back(std::string(name), std::string(value));
    return *this;
}

ContentHash CacheKeyBuilder::build() const {
    auto fields = m_fields;
    std::stable_sort(fields.begin(), fields.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    auto deps = m_dependencies;
    std::sort(deps.begin(), deps.end());
    ContentHasher h;
    h.updateField("thesoryta.cachekey.v1");
    h.updateU64(fields.size());
    for (const auto& [k, v] : fields) {
        h.updateField(k);
        h.updateField(v);
    }
    h.updateU64(deps.size());
    for (const auto& d : deps) {
        h.update(d.bytes);
    }
    return h.finish();
}

} // namespace thesoryta
