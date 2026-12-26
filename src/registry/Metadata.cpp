#include <thesoryta/registry/Metadata.hpp>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string>
#include <type_traits>

#include <axiontela/serialization/ByteStream.hpp>

#if defined(_LIBCPP_VERSION)
#include <cerrno>
#include <cmath>
#include <locale.h>
#include <stdlib.h>
#if defined(__APPLE__) || defined(__FreeBSD__)
#include <xlocale.h>
#endif
#endif

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

constexpr u8 kBinaryVersion = 1;
constexpr std::string_view kSidecarHeader = "# thesoryta asset metadata v1";

enum class PropTag : u8 { Bool = 0, Int = 1, Float = 2, String = 3, Bytes = 4 };

bool validTag(std::string_view t) noexcept {
    if (t.empty() || t.size() > 64) {
        return false;
    }
    for (const char c : t) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool validKey(std::string_view k) noexcept {
    if (k.empty() || k.size() > 128) {
        return false;
    }
    for (const char c : k) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '.' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

void writeId(axiontela::ByteWriter& w, const AssetId& id) {
    w.fixed64(id.high());
    w.fixed64(id.low());
}

AssetId readId(axiontela::ByteReader& r) {
    const u64 hi = r.fixed64();
    const u64 lo = r.fixed64();
    return AssetId::fromParts(hi, lo);
}

void writeHash(axiontela::ByteWriter& w, const ContentHash& h) {
    w.bytes(h.bytes);
}

ContentHash readHash(axiontela::ByteReader& r) {
    ContentHash h;
    const u8* p = r.take(32);
    if (p != nullptr) {
        std::memcpy(h.bytes.data(), p, 32);
    }
    return h;
}

// --- 사이드카 텍스트 이스케이프: \\ \n \r \t 만 ---
std::string escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        switch (c) {
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(c);
        }
    }
    return out;
}

Result<std::string> unescape(std::string_view s, usize line) {
    std::string out;
    out.reserve(s.size());
    for (usize i = 0; i < s.size(); ++i) {
        if (s[i] != '\\') {
            out.push_back(s[i]);
            continue;
        }
        if (i + 1 >= s.size()) {
            return makeError(ErrorCode::ParseError, "dangling escape", "line " + std::to_string(line));
        }
        switch (s[++i]) {
        case '\\':
            out.push_back('\\');
            break;
        case 'n':
            out.push_back('\n');
            break;
        case 'r':
            out.push_back('\r');
            break;
        case 't':
            out.push_back('\t');
            break;
        default:
            return makeError(ErrorCode::ParseError, "unknown escape", "line " + std::to_string(line));
        }
    }
    return out;
}

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

template <class T>
bool parseNumber(std::string_view s, T& out) {
#if defined(_LIBCPP_VERSION)
    if constexpr (std::is_floating_point_v<T>) {
        // libc++ 는 (LLVM 19 까지) 실수 from_chars 가 없어 "C" 로캘 고정 strtod_l 로 같은 문법만 받는다
        if (s.empty() || s.front() == '+' || s.front() == ' ' || s.front() == '\t' ||
            s.find_first_of("xX") != std::string_view::npos) {
            return false;
        }
        static const locale_t cLocale = ::newlocale(LC_ALL_MASK, "C", locale_t{});
        const std::string text(s);
        char* end = nullptr;
        errno = 0;
        const f64 v = ::strtod_l(text.c_str(), &end, cLocale);
        if (end != text.c_str() + text.size() || (errno == ERANGE && std::isinf(v))) {
            return false;
        }
        out = static_cast<T>(v);
        return true;
    } else
#endif
    {
        const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
        return ec == std::errc{} && p == s.data() + s.size();
    }
}

std::string formatDouble(f64 v) {
    char buf[64];
    const auto [p, ec] = std::to_chars(buf, buf + sizeof(buf), v); // 가장 짧은 왕복 표현
    return ec == std::errc{} ? std::string(buf, p) : std::string("0");
}

void putInt(PropertyMap& p, std::string_view key, i64 v, i64 def = 0) {
    if (v != def) {
        p.insert_or_assign(std::string(key), PropertyValue{v});
    }
}
void putFloat(PropertyMap& p, std::string_view key, f64 v) {
    if (v != 0) {
        p.insert_or_assign(std::string(key), PropertyValue{v});
    }
}
void putString(PropertyMap& p, std::string_view key, const std::string& v) {
    if (!v.empty()) {
        p.insert_or_assign(std::string(key), PropertyValue{v});
    }
}
u32 getU32(const PropertyMap& p, std::string_view key) {
    const auto v = propertyInt(p, key);
    return v && *v >= 0 && *v <= 0xFFFF'FFFF ? static_cast<u32>(*v) : 0u;
}
u64 getU64(const PropertyMap& p, std::string_view key) {
    const auto v = propertyInt(p, key);
    return v && *v >= 0 ? static_cast<u64>(*v) : 0u;
}
f64 getF64(const PropertyMap& p, std::string_view key) {
    if (const auto v = propertyFloat(p, key)) {
        return *v;
    }
    if (const auto i = propertyInt(p, key)) {
        return static_cast<f64>(*i);
    }
    return 0;
}
std::string getString(const PropertyMap& p, std::string_view key) {
    const auto v = propertyString(p, key);
    return v ? std::string(*v) : std::string{};
}

} // namespace

std::string_view dependencyKindName(DependencyKind kind) noexcept {
    switch (kind) {
    case DependencyKind::Required:
        return "required";
    case DependencyKind::Optional:
        return "optional";
    case DependencyKind::Soft:
        return "soft";
    }
    return "unknown";
}

void AssetMetadata::normalize() {
    std::sort(tags.begin(), tags.end());
    tags.erase(std::unique(tags.begin(), tags.end()), tags.end());
}

Result<void> validateMetadata(const AssetMetadata& m, const SecurityLimits& limits) {
    const std::string ctx = m.virtualPath.empty() ? m.id.toString() : m.virtualPath;
    if (!m.id.valid()) {
        return makeError(ErrorCode::ValidationFailed, "asset id is invalid (nil)", ctx);
    }
    if (m.typeName.empty() || m.typeName.size() > 128) {
        return makeError(ErrorCode::ValidationFailed, "asset type name must be 1..128 bytes", ctx);
    }
    if (m.tags.size() > limits.maxTags) {
        return makeError(ErrorCode::ValidationFailed, "too many tags", ctx);
    }
    for (const auto& t : m.tags) {
        if (!validTag(t)) {
            return makeError(ErrorCode::ValidationFailed, "invalid tag '" + t + "' (expected [a-z0-9_.-]{1,64})", ctx);
        }
    }
    if (m.dependencies.size() > limits.maxDependenciesPerAsset) {
        return makeError(ErrorCode::ValidationFailed, "too many dependencies", ctx);
    }
    for (const auto& d : m.dependencies) {
        if (!d.id.valid()) {
            return makeError(ErrorCode::ValidationFailed, "dependency id is invalid (nil)", ctx);
        }
        if (d.id == m.id) {
            return makeError(ErrorCode::ValidationFailed, "asset depends on itself", ctx);
        }
        if (static_cast<u8>(d.kind) > 2) {
            return makeError(ErrorCode::ValidationFailed, "unknown dependency kind", ctx);
        }
    }
    for (const auto& [k, v] : m.properties) {
        if (!validKey(k)) {
            return makeError(ErrorCode::ValidationFailed, "invalid property key '" + k + "'", ctx);
        }
        const usize size = std::visit(
            [](const auto& x) -> usize {
                using T = std::decay_t<decltype(x)>;
                if constexpr (std::is_same_v<T, std::string> || std::is_same_v<T, std::vector<u8>>) {
                    return x.size();
                } else {
                    return sizeof(x);
                }
            },
            v);
        if (size > limits.maxPropertyBytes) {
            return makeError(ErrorCode::ValidationFailed, "property '" + k + "' is larger than the limit", ctx);
        }
    }
    return {};
}

void encodeMetadata(const AssetMetadata& m, std::vector<u8>& out) {
    axiontela::ByteWriter w(out);
    w.u8v(kBinaryVersion);
    writeId(w, m.id);
    w.string(m.name);
    w.string(m.typeName);
    w.string(m.sourcePath);
    w.string(m.virtualPath);
    writeHash(w, m.contentHash);
    w.varU(m.fileSize);
    w.varI(m.createdNs);
    w.varI(m.modifiedNs);
    w.varI(m.importedNs);
    w.varU(m.version.value);
    w.string(m.importer);
    w.varU(m.importerVersion);
    w.string(m.importSettings);
    w.varU(m.dependencies.size());
    for (const auto& d : m.dependencies) {
        writeId(w, d.id);
        w.u8v(static_cast<u8>(d.kind));
        writeHash(w, d.expectedHash);
    }
    w.varU(m.tags.size());
    for (const auto& t : m.tags) {
        w.string(t);
    }
    w.string(m.author);
    w.string(m.license);
    w.string(m.compression);
    w.string(m.platform);
    w.varU(m.properties.size());
    for (const auto& [k, v] : m.properties) {
        w.string(k);
        std::visit(
            [&](const auto& x) {
                using T = std::decay_t<decltype(x)>;
                if constexpr (std::is_same_v<T, bool>) {
                    w.u8v(static_cast<u8>(PropTag::Bool));
                    w.u8v(x ? 1 : 0);
                } else if constexpr (std::is_same_v<T, i64>) {
                    w.u8v(static_cast<u8>(PropTag::Int));
                    w.varI(x);
                } else if constexpr (std::is_same_v<T, f64>) {
                    w.u8v(static_cast<u8>(PropTag::Float));
                    w.f64le(x);
                } else if constexpr (std::is_same_v<T, std::string>) {
                    w.u8v(static_cast<u8>(PropTag::String));
                    w.string(x);
                } else {
                    w.u8v(static_cast<u8>(PropTag::Bytes));
                    w.varU(x.size());
                    w.bytes(x);
                }
            },
            v);
    }
}

Result<AssetMetadata> decodeMetadata(std::span<const u8> bytes, const SecurityLimits& limits) {
    axiontela::ByteReader r(bytes);
    const usize maxStr = limits.maxPropertyBytes;
    AssetMetadata m;
    const u8 version = r.u8v();
    if (!r.error() && version != kBinaryVersion) {
        return makeError(ErrorCode::VersionMismatch, "unsupported metadata format version " + std::to_string(version));
    }
    m.id = readId(r);
    m.name = r.string(maxStr);
    m.typeName = r.string(maxStr);
    m.sourcePath = r.string(maxStr);
    m.virtualPath = r.string(maxStr);
    m.contentHash = readHash(r);
    m.fileSize = r.varU();
    m.createdNs = r.varI();
    m.modifiedNs = r.varI();
    m.importedNs = r.varI();
    m.version.value = r.varU();
    m.importer = r.string(maxStr);
    m.importerVersion = static_cast<u32>(std::min<u64>(r.varU(), 0xFFFF'FFFFu));
    m.importSettings = r.string(maxStr);
    const u64 depCount = r.varU();
    // 한 의존 = 16 + 1 + 32 바이트 — 남은 바이트로 개수를 먼저 막는다 (큰 reserve 방지)
    if (r.error() || depCount > limits.maxDependenciesPerAsset || depCount * 49 > r.remaining()) {
        return makeError(ErrorCode::ParseError, "metadata: bad dependency count");
    }
    m.dependencies.reserve(static_cast<usize>(depCount));
    for (u64 i = 0; i < depCount; ++i) {
        AssetDependency d;
        d.id = readId(r);
        const u8 kind = r.u8v();
        if (kind > 2) {
            return makeError(ErrorCode::ParseError, "metadata: unknown dependency kind");
        }
        d.kind = static_cast<DependencyKind>(kind);
        d.expectedHash = readHash(r);
        m.dependencies.push_back(d);
    }
    const u64 tagCount = r.varU();
    if (r.error() || tagCount > limits.maxTags || tagCount > r.remaining()) {
        return makeError(ErrorCode::ParseError, "metadata: bad tag count");
    }
    for (u64 i = 0; i < tagCount; ++i) {
        m.tags.emplace_back(r.string(64));
    }
    m.author = r.string(maxStr);
    m.license = r.string(maxStr);
    m.compression = r.string(maxStr);
    m.platform = r.string(maxStr);
    const u64 propCount = r.varU();
    if (r.error() || propCount > r.remaining()) {
        return makeError(ErrorCode::ParseError, "metadata: bad property count");
    }
    for (u64 i = 0; i < propCount && !r.error(); ++i) {
        std::string key(r.string(128));
        const u8 tag = r.u8v();
        PropertyValue v;
        switch (static_cast<PropTag>(tag)) {
        case PropTag::Bool:
            v = r.u8v() != 0;
            break;
        case PropTag::Int:
            v = r.varI();
            break;
        case PropTag::Float:
            v = r.f64le();
            break;
        case PropTag::String:
            v = std::string(r.string(maxStr));
            break;
        case PropTag::Bytes: {
            const u64 n = r.varU();
            if (n > maxStr) {
                return makeError(ErrorCode::ParseError, "metadata: property too large");
            }
            const u8* p = r.take(static_cast<usize>(n));
            v = p != nullptr ? std::vector<u8>(p, p + n) : std::vector<u8>{};
            break;
        }
        default:
            return makeError(ErrorCode::ParseError, "metadata: unknown property type");
        }
        if (!m.properties.emplace(std::move(key), std::move(v)).second) {
            return makeError(ErrorCode::ParseError, "metadata: duplicate property key");
        }
    }
    if (r.error()) {
        return makeError(ErrorCode::ParseError, "metadata: truncated or malformed");
    }
    if (!r.atEnd()) {
        return makeError(ErrorCode::ParseError, "metadata: trailing bytes");
    }
    if (auto ok = validateMetadata(m, limits); !ok) {
        return std::unexpected(ok.error());
    }
    return m;
}

std::string writeSidecar(const AssetMetadata& m) {
    std::string out(kSidecarHeader);
    out += '\n';
    auto line = [&](std::string_view key, std::string_view value) {
        out.append(key);
        out += " = ";
        out += escape(value);
        out += '\n';
    };
    line("id", m.id.toString());
    line("type", m.typeName);
    if (!m.name.empty()) {
        line("name", m.name);
    }
    if (!m.importer.empty()) {
        line("importer", m.importer);
        line("importer_version", std::to_string(m.importerVersion));
    }
    if (!m.importSettings.empty()) {
        line("import_settings", m.importSettings);
    }
    for (const auto& t : m.tags) {
        line("tag", t);
    }
    for (const auto& d : m.dependencies) {
        std::string v = d.id.toString() + " " + std::string(dependencyKindName(d.kind));
        if (!d.expectedHash.isZero()) {
            v += " " + d.expectedHash.toString();
        }
        line("dependency", v);
    }
    if (!m.author.empty()) {
        line("author", m.author);
    }
    if (!m.license.empty()) {
        line("license", m.license);
    }
    if (!m.compression.empty()) {
        line("compression", m.compression);
    }
    if (!m.platform.empty()) {
        line("platform", m.platform);
    }
    for (const auto& [k, v] : m.properties) {
        std::visit(
            [&](const auto& x) {
                using T = std::decay_t<decltype(x)>;
                if constexpr (std::is_same_v<T, bool>) {
                    line("property." + k + ":b", x ? "true" : "false");
                } else if constexpr (std::is_same_v<T, i64>) {
                    line("property." + k + ":i", std::to_string(x));
                } else if constexpr (std::is_same_v<T, f64>) {
                    line("property." + k + ":f", formatDouble(x));
                } else if constexpr (std::is_same_v<T, std::string>) {
                    line("property." + k + ":s", x);
                }
                // 바이트 속성은 사이드카에 쓰지 않는다 (색인 · 패키지 전용)
            },
            v);
    }
    return out;
}

Result<AssetMetadata> parseSidecar(std::string_view text, const SecurityLimits& limits) {
    if (text.size() > (usize{4} << 20)) {
        return makeError(ErrorCode::OutOfRange, "sidecar is larger than 4 MiB");
    }
    AssetMetadata m;
    bool haveId = false;
    bool haveType = false;
    usize lineNo = 0;
    bool first = true;
    while (!text.empty()) {
        const usize nl = text.find('\n');
        std::string_view raw = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        ++lineNo;
        const std::string_view lineText = trim(raw);
        if (first) {
            first = false;
            if (lineText != kSidecarHeader) {
                return makeError(ErrorCode::ParseError, "sidecar: missing header '" + std::string(kSidecarHeader) + "'");
            }
            continue;
        }
        if (lineText.empty() || lineText.front() == '#') {
            continue;
        }
        const usize eq = lineText.find(" = ");
        if (eq == std::string_view::npos) {
            return makeError(ErrorCode::ParseError, "sidecar: expected 'key = value'", "line " + std::to_string(lineNo));
        }
        const std::string_view key = lineText.substr(0, eq);
        auto value = unescape(lineText.substr(eq + 3), lineNo);
        if (!value) {
            return std::unexpected(value.error());
        }
        const std::string ctx = "line " + std::to_string(lineNo);
        if (key == "id") {
            auto id = AssetId::parse(*value);
            if (!id) {
                return makeError(ErrorCode::ParseError, "sidecar: " + id.error().message, ctx);
            }
            m.id = *id;
            haveId = true;
        } else if (key == "type") {
            m.typeName = *value;
            haveType = true;
        } else if (key == "name") {
            m.name = *value;
        } else if (key == "importer") {
            m.importer = *value;
        } else if (key == "importer_version") {
            if (!parseNumber(std::string_view(*value), m.importerVersion)) {
                return makeError(ErrorCode::ParseError, "sidecar: bad importer_version", ctx);
            }
        } else if (key == "import_settings") {
            m.importSettings = *value;
        } else if (key == "tag") {
            m.tags.push_back(*value);
        } else if (key == "dependency") {
            std::string_view v = *value;
            const usize sp = v.find(' ');
            if (sp == std::string_view::npos) {
                return makeError(ErrorCode::ParseError, "sidecar: dependency needs '<id> <kind>'", ctx);
            }
            auto id = AssetId::parse(v.substr(0, sp));
            if (!id) {
                return makeError(ErrorCode::ParseError, "sidecar: bad dependency id", ctx);
            }
            std::string_view rest = v.substr(sp + 1);
            const usize sp2 = rest.find(' ');
            const std::string_view kind = rest.substr(0, sp2);
            AssetDependency d{*id, DependencyKind::Required, {}};
            if (kind == "required") {
                d.kind = DependencyKind::Required;
            } else if (kind == "optional") {
                d.kind = DependencyKind::Optional;
            } else if (kind == "soft") {
                d.kind = DependencyKind::Soft;
            } else {
                return makeError(ErrorCode::ParseError, "sidecar: unknown dependency kind", ctx);
            }
            if (sp2 != std::string_view::npos) {
                auto h = ContentHash::parse(rest.substr(sp2 + 1));
                if (!h) {
                    return makeError(ErrorCode::ParseError, "sidecar: bad dependency hash", ctx);
                }
                d.expectedHash = *h;
            }
            m.dependencies.push_back(d);
        } else if (key == "author") {
            m.author = *value;
        } else if (key == "license") {
            m.license = *value;
        } else if (key == "compression") {
            m.compression = *value;
        } else if (key == "platform") {
            m.platform = *value;
        } else if (key.starts_with("property.")) {
            const std::string_view rest = key.substr(9);
            const usize colon = rest.rfind(':');
            if (colon == std::string_view::npos || colon + 2 != rest.size()) {
                return makeError(ErrorCode::ParseError, "sidecar: property key needs a type suffix (:b :i :f :s)", ctx);
            }
            std::string pkey(rest.substr(0, colon));
            PropertyValue pv;
            switch (rest.back()) {
            case 'b':
                if (*value != "true" && *value != "false") {
                    return makeError(ErrorCode::ParseError, "sidecar: bool must be true/false", ctx);
                }
                pv = *value == "true";
                break;
            case 'i': {
                i64 iv = 0;
                if (!parseNumber(std::string_view(*value), iv)) {
                    return makeError(ErrorCode::ParseError, "sidecar: bad integer", ctx);
                }
                pv = iv;
                break;
            }
            case 'f': {
                f64 fv = 0;
                if (!parseNumber(std::string_view(*value), fv)) {
                    return makeError(ErrorCode::ParseError, "sidecar: bad number", ctx);
                }
                pv = fv;
                break;
            }
            case 's':
                pv = *value;
                break;
            default:
                return makeError(ErrorCode::ParseError, "sidecar: unknown property type suffix", ctx);
            }
            if (!m.properties.emplace(std::move(pkey), std::move(pv)).second) {
                return makeError(ErrorCode::ParseError, "sidecar: duplicate property", ctx);
            }
        } else {
            return makeError(ErrorCode::ParseError, "sidecar: unknown key '" + std::string(key) + "'", ctx);
        }
    }
    if (!haveId || !haveType) {
        return makeError(ErrorCode::ParseError, "sidecar: 'id' and 'type' are required");
    }
    m.normalize();
    if (auto ok = validateMetadata(m, limits); !ok) {
        return std::unexpected(ok.error());
    }
    return m;
}

std::optional<i64> propertyInt(const PropertyMap& p, std::string_view key) {
    const auto it = p.find(key);
    if (it == p.end()) {
        return std::nullopt;
    }
    if (const auto* v = std::get_if<i64>(&it->second)) {
        return *v;
    }
    return std::nullopt;
}

std::optional<f64> propertyFloat(const PropertyMap& p, std::string_view key) {
    const auto it = p.find(key);
    if (it == p.end()) {
        return std::nullopt;
    }
    if (const auto* v = std::get_if<f64>(&it->second)) {
        return *v;
    }
    return std::nullopt;
}

std::optional<std::string_view> propertyString(const PropertyMap& p, std::string_view key) {
    const auto it = p.find(key);
    if (it == p.end()) {
        return std::nullopt;
    }
    if (const auto* v = std::get_if<std::string>(&it->second)) {
        return std::string_view(*v);
    }
    return std::nullopt;
}

std::optional<bool> propertyBool(const PropertyMap& p, std::string_view key) {
    const auto it = p.find(key);
    if (it == p.end()) {
        return std::nullopt;
    }
    if (const auto* v = std::get_if<bool>(&it->second)) {
        return *v;
    }
    return std::nullopt;
}

ImageMetadata ImageMetadata::readFrom(const PropertyMap& p) {
    return ImageMetadata{getU32(p, "image.width"),        getU32(p, "image.height"),
                         getU32(p, "image.channels"),     getString(p, "image.pixel_format"),
                         getString(p, "image.color_space"), getString(p, "image.alpha_mode"),
                         getU32(p, "image.mip_count")};
}

void ImageMetadata::writeTo(PropertyMap& p) const {
    putInt(p, "image.width", width);
    putInt(p, "image.height", height);
    putInt(p, "image.channels", channels);
    putString(p, "image.pixel_format", pixelFormat);
    putString(p, "image.color_space", colorSpace);
    putString(p, "image.alpha_mode", alphaMode);
    putInt(p, "image.mip_count", mipCount);
}

AudioMetadata AudioMetadata::readFrom(const PropertyMap& p) {
    return AudioMetadata{getU32(p, "audio.sample_rate"), getU32(p, "audio.channels"), getF64(p, "audio.duration"),
                         getString(p, "audio.codec"), getU32(p, "audio.bitrate")};
}

void AudioMetadata::writeTo(PropertyMap& p) const {
    putInt(p, "audio.sample_rate", sampleRate);
    putInt(p, "audio.channels", channels);
    putFloat(p, "audio.duration", durationSeconds);
    putString(p, "audio.codec", codec);
    putInt(p, "audio.bitrate", bitrate);
}

ModelMetadata ModelMetadata::readFrom(const PropertyMap& p) {
    ModelMetadata m;
    m.vertexCount = getU64(p, "model.vertex_count");
    m.indexCount = getU64(p, "model.index_count");
    m.meshCount = getU32(p, "model.mesh_count");
    m.materialCount = getU32(p, "model.material_count");
    m.boneCount = getU32(p, "model.bone_count");
    static constexpr const char* kMin[3] = {"model.bounds_min_x", "model.bounds_min_y", "model.bounds_min_z"};
    static constexpr const char* kMax[3] = {"model.bounds_max_x", "model.bounds_max_y", "model.bounds_max_z"};
    for (int i = 0; i < 3; ++i) {
        m.boundsMin[i] = getF64(p, kMin[i]);
        m.boundsMax[i] = getF64(p, kMax[i]);
    }
    m.coordinateSystem = getString(p, "model.coordinate_system");
    m.unitScale = getF64(p, "model.unit_scale");
    return m;
}

void ModelMetadata::writeTo(PropertyMap& p) const {
    putInt(p, "model.vertex_count", static_cast<i64>(vertexCount));
    putInt(p, "model.index_count", static_cast<i64>(indexCount));
    putInt(p, "model.mesh_count", meshCount);
    putInt(p, "model.material_count", materialCount);
    putInt(p, "model.bone_count", boneCount);
    static constexpr const char* kMin[3] = {"model.bounds_min_x", "model.bounds_min_y", "model.bounds_min_z"};
    static constexpr const char* kMax[3] = {"model.bounds_max_x", "model.bounds_max_y", "model.bounds_max_z"};
    for (int i = 0; i < 3; ++i) {
        putFloat(p, kMin[i], boundsMin[i]);
        putFloat(p, kMax[i], boundsMax[i]);
    }
    putString(p, "model.coordinate_system", coordinateSystem);
    putFloat(p, "model.unit_scale", unitScale);
}

} // namespace thesoryta
