#include <thesoryta/serivexa/MetadataJson.hpp>

#include <algorithm>
#include <serivexa/json/Json.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::serivexa_adapter {

namespace {

Error fromSerivexa(const serivexa::SerializationError& err, std::string_view ctx) {
    Error e = err.toAxiontelaError();
    if (e.context.empty()) {
        e.context = std::string(ctx);
    }
    return e;
}

std::optional<DependencyKind> parseDepKind(std::string_view s) noexcept {
    if (s == "required") {
        return DependencyKind::Required;
    }
    if (s == "optional") {
        return DependencyKind::Optional;
    }
    if (s == "soft") {
        return DependencyKind::Soft;
    }
    return std::nullopt;
}

serivexa::Object toJsonObject(const AssetMetadata& rawMeta, const JsonExportOptions& opt) {
    AssetMetadata m = rawMeta;
    m.normalize();

    serivexa::Object obj;
    obj.set("schemaVersion", serivexa::Value(static_cast<u64>(kMetadataJsonSchemaVersion)));
    obj.set("id", serivexa::Value(m.id.toString()));
    if (opt.includeEmptyFields || !m.name.empty()) {
        obj.set("name", serivexa::Value(m.name));
    }
    if (opt.includeEmptyFields || !m.typeName.empty()) {
        obj.set("type", serivexa::Value(m.typeName));
    }
    if (opt.includeEmptyFields || !m.sourcePath.empty()) {
        obj.set("sourcePath", serivexa::Value(m.sourcePath));
    }
    if (opt.includeEmptyFields || !m.virtualPath.empty()) {
        obj.set("virtualPath", serivexa::Value(m.virtualPath));
    }
    if (!m.contentHash.isZero()) {
        obj.set("contentHash", serivexa::Value(m.contentHash.toString()));
    }
    if (opt.includeEmptyFields || m.fileSize != 0) {
        obj.set("fileSize", serivexa::Value(m.fileSize));
    }
    if (opt.includeEmptyFields || m.version.value != 0) {
        obj.set("version", serivexa::Value(m.version.value));
    }
    if (opt.includeEmptyFields || !m.importer.empty()) {
        obj.set("importer", serivexa::Value(m.importer));
    }
    if (opt.includeEmptyFields || m.importerVersion != 0) {
        obj.set("importerVersion", serivexa::Value(static_cast<u64>(m.importerVersion)));
    }
    if (opt.includeEmptyFields || !m.importSettings.empty()) {
        obj.set("importSettings", serivexa::Value(m.importSettings));
    }
    if (opt.includeEmptyFields || !m.tags.empty()) {
        serivexa::Array tags;
        tags.reserve(m.tags.size());
        for (const auto& t : m.tags) {
            tags.emplace_back(t);
        }
        obj.set("tags", serivexa::Value(std::move(tags)));
    }
    if (opt.includeEmptyFields || !m.dependencies.empty()) {
        serivexa::Array deps;
        deps.reserve(m.dependencies.size());
        for (const auto& d : m.dependencies) {
            serivexa::Object dobj;
            dobj.set("id", serivexa::Value(d.id.toString()));
            dobj.set("kind", serivexa::Value(dependencyKindName(d.kind)));
            if (!d.expectedHash.isZero()) {
                dobj.set("expectedHash", serivexa::Value(d.expectedHash.toString()));
            }
            deps.emplace_back(std::move(dobj));
        }
        obj.set("dependencies", serivexa::Value(std::move(deps)));
    }
    if (opt.includeEmptyFields || !m.author.empty()) {
        obj.set("author", serivexa::Value(m.author));
    }
    if (opt.includeEmptyFields || !m.license.empty()) {
        obj.set("license", serivexa::Value(m.license));
    }
    if (opt.includeEmptyFields || !m.compression.empty()) {
        obj.set("compression", serivexa::Value(m.compression));
    }
    if (opt.includeEmptyFields || !m.platform.empty()) {
        obj.set("platform", serivexa::Value(m.platform));
    }
    if (!m.properties.empty()) {
        serivexa::Object props;
        for (const auto& [k, v] : m.properties) {
            std::visit(
                [&](const auto& val) {
                    using T = std::decay_t<decltype(val)>;
                    if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, i64> || std::is_same_v<T, f64> ||
                                  std::is_same_v<T, std::string>) {
                        props.set(k, serivexa::Value(val));
                    } else if constexpr (std::is_same_v<T, std::vector<u8>>) {
                        props.set(k, serivexa::Value::binary(val));
                    }
                },
                v);
        }
        obj.set("properties", serivexa::Value(std::move(props)));
    }
    if (opt.sortKeys) {
        obj.sortKeys(true);
    }
    return obj;
}

} // namespace

Result<std::string> exportMetadataJson(const AssetMetadata& meta, JsonExportOptions options) {
    if (auto ok = validateMetadata(meta); !ok) {
        return std::unexpected(ok.error());
    }
    serivexa::Value root(toJsonObject(meta, options));
    serivexa::json::WriteOptions wopt;
    wopt.indent = options.pretty ? 2 : -1;
    wopt.sortKeys = options.sortKeys;
    wopt.serialization.deterministic = true;
    std::string out;
    if (auto st = serivexa::json::writeTo(out, root, wopt); !st) {
        return std::unexpected(fromSerivexa(st.error(), "exportMetadataJson"));
    }
    return out;
}

Result<AssetMetadata> importMetadataJson(std::string_view jsonText, const SecurityLimits& limits) {
    serivexa::json::ParseOptions popt;
    popt.acceptBase64Binary = true;
    auto doc = serivexa::json::parse(jsonText, popt);
    if (!doc) {
        return std::unexpected(fromSerivexa(doc.error(), "importMetadataJson"));
    }
    if (!doc->isObject()) {
        return makeError(ErrorCode::ValidationFailed, "metadata JSON root must be an object");
    }
    const auto* obj = doc->getObject();
    if (obj == nullptr) {
        return makeError(ErrorCode::ValidationFailed, "metadata JSON root is not an object");
    }

    // 스키마 버전 검증 및 마이그레이션 (0/1 = Sandbox .meta 및 v1 호환, 2 = 현재)
    u64 schemaVersion = 1;
    if (const auto* sv = obj->find("schemaVersion"); sv != nullptr && !sv->isNull()) {
        if (auto n = sv->asUInt()) {
            schemaVersion = *n;
        } else {
            return makeError(ErrorCode::ValidationFailed, "schemaVersion must be an unsigned integer");
        }
    }
    if (schemaVersion > kMetadataJsonSchemaVersion) {
        return makeError(ErrorCode::Unsupported,
                         "unsupported metadata JSON schemaVersion " + std::to_string(schemaVersion));
    }

    AssetMetadata m;
    // id (v2: "id", Sandbox .meta 레거시 호환: "asset_id" 또는 "guid")
    auto readStringField = [&](std::initializer_list<std::string_view> keys) -> std::optional<std::string> {
        for (const auto k : keys) {
            if (const auto* v = obj->find(k); v != nullptr && v->isString()) {
                if (auto s = v->asString()) {
                    return std::string(*s);
                }
            }
        }
        return std::nullopt;
    };

    if (auto idStr = readStringField({"id", "asset_id", "guid"})) {
        auto parsed = AssetId::parse(*idStr);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        m.id = *parsed;
    } else {
        return makeError(ErrorCode::ValidationFailed, "metadata JSON is missing required 'id' field");
    }

    if (auto v = readStringField({"name"})) {
        m.name = std::move(*v);
    }
    if (auto v = readStringField({"type", "typeName", "asset_type"})) {
        m.typeName = std::move(*v);
    }
    if (auto v = readStringField({"sourcePath", "source"})) {
        m.sourcePath = std::move(*v);
    }
    if (auto v = readStringField({"virtualPath", "virtual_path"})) {
        m.virtualPath = std::move(*v);
    }
    if (auto v = readStringField({"contentHash", "content_hash"})) {
        auto h = ContentHash::parse(*v);
        if (!h) {
            return std::unexpected(h.error());
        }
        m.contentHash = *h;
    }
    if (const auto* v = obj->find("fileSize"); v != nullptr && !v->isNull()) {
        if (auto sz = v->asUInt()) {
            m.fileSize = *sz;
        } else {
            return makeError(ErrorCode::ValidationFailed, "fileSize must be an unsigned integer");
        }
    }
    if (const auto* v = obj->find("version"); v != nullptr && !v->isNull()) {
        if (auto ver = v->asUInt()) {
            m.version = AssetVersion{*ver};
        } else {
            return makeError(ErrorCode::ValidationFailed, "version must be an unsigned integer");
        }
    }
    if (auto v = readStringField({"importer"})) {
        m.importer = std::move(*v);
    }
    if (const auto* v = obj->find("importerVersion"); v != nullptr && !v->isNull()) {
        if (auto iv = v->asUInt()) {
            m.importerVersion = static_cast<u32>(*iv);
        }
    }
    if (auto v = readStringField({"importSettings"})) {
        m.importSettings = std::move(*v);
    }
    if (auto v = readStringField({"author"})) {
        m.author = std::move(*v);
    }
    if (auto v = readStringField({"license"})) {
        m.license = std::move(*v);
    }
    if (auto v = readStringField({"compression"})) {
        m.compression = std::move(*v);
    }
    if (auto v = readStringField({"platform"})) {
        m.platform = std::move(*v);
    }

    if (const auto* tags = obj->find("tags"); tags != nullptr && tags->isArray()) {
        if (const auto* arr = tags->getArray()) {
            for (const auto& item : *arr) {
                if (auto s = item.asString()) {
                    m.tags.emplace_back(*s);
                } else {
                    return makeError(ErrorCode::ValidationFailed, "tags array must contain only strings");
                }
            }
        }
    }

    if (const auto* deps = obj->find("dependencies"); deps != nullptr && deps->isArray()) {
        if (const auto* arr = deps->getArray()) {
            for (const auto& item : *arr) {
                if (item.isString()) {
                    // v1 / Sandbox 레거시 축약 형식: 문자열 id 배열
                    auto depId = AssetId::parse(*item.asString());
                    if (!depId) {
                        return std::unexpected(depId.error());
                    }
                    m.dependencies.push_back({*depId, DependencyKind::Required, {}});
                    continue;
                }
                if (!item.isObject()) {
                    return makeError(ErrorCode::ValidationFailed, "dependency entry must be an object or id string");
                }
                const auto* dobj = item.getObject();
                const auto* idv = dobj->find("id");
                if (idv == nullptr || !idv->isString()) {
                    return makeError(ErrorCode::ValidationFailed, "dependency object missing 'id'");
                }
                auto depId = AssetId::parse(*idv->asString());
                if (!depId) {
                    return std::unexpected(depId.error());
                }
                DependencyKind kind = DependencyKind::Required;
                if (const auto* kv = dobj->find("kind"); kv != nullptr && kv->isString()) {
                    auto parsedKind = parseDepKind(*kv->asString());
                    if (!parsedKind) {
                        return makeError(ErrorCode::ValidationFailed, "unknown dependency kind");
                    }
                    kind = *parsedKind;
                }
                ContentHash expected{};
                if (const auto* hv = dobj->find("expectedHash"); hv != nullptr && hv->isString()) {
                    auto parsedHash = ContentHash::parse(*hv->asString());
                    if (!parsedHash) {
                        return std::unexpected(parsedHash.error());
                    }
                    expected = *parsedHash;
                }
                m.dependencies.push_back({*depId, kind, expected});
            }
        }
    }

    if (const auto* props = obj->find("properties"); props != nullptr && props->isObject()) {
        if (const auto* pobj = props->getObject()) {
            for (const auto& [k, v] : *pobj) {
                switch (v.type()) {
                case serivexa::ValueType::Bool:
                    m.properties.emplace(k, *v.asBool());
                    break;
                case serivexa::ValueType::Int:
                    m.properties.emplace(k, *v.asInt());
                    break;
                case serivexa::ValueType::UInt:
                    m.properties.emplace(k, static_cast<i64>(*v.asUInt()));
                    break;
                case serivexa::ValueType::Float:
                    m.properties.emplace(k, *v.asDouble());
                    break;
                case serivexa::ValueType::String:
                    m.properties.emplace(k, std::string(*v.asString()));
                    break;
                case serivexa::ValueType::Binary: {
                    const auto b = *v.asBinary();
                    m.properties.emplace(k, std::vector<u8>(b.begin(), b.end()));
                    break;
                }
                default:
                    return makeError(ErrorCode::ValidationFailed, "unsupported property value type in JSON", k);
                }
            }
        }
    }

    m.normalize();
    if (auto ok = validateMetadata(m, limits); !ok) {
        return std::unexpected(ok.error());
    }
    return m;
}

Result<ContentHash> deterministicMetadataHash(const AssetMetadata& meta) {
    auto json = exportMetadataJson(meta, {.pretty = false, .sortKeys = true, .includeEmptyFields = false});
    if (!json) {
        return std::unexpected(json.error());
    }
    return ContentHash::of(std::string_view(*json));
}

} // namespace thesoryta::serivexa_adapter
