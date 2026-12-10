#include <thesoryta/vfs/VirtualPath.hpp>

#include <array>
#include <vector>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

char lowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool isReservedDeviceName(std::string_view segment) noexcept {
    // 확장자를 뗀 이름 ("con.txt" → "con") 이 예약 이름이면 Windows 는 장치를 연다
    const usize dot = segment.find('.');
    const std::string_view stem = segment.substr(0, dot);
    std::string lower;
    lower.reserve(stem.size());
    for (const char c : stem) {
        lower.push_back(lowerAscii(c));
    }
    static constexpr std::array<std::string_view, 4> kNames = {"con", "prn", "aux", "nul"};
    for (const auto n : kNames) {
        if (lower == n) {
            return true;
        }
    }
    if (lower.size() == 4 && (lower.starts_with("com") || lower.starts_with("lpt")) && lower[3] >= '1' &&
        lower[3] <= '9') {
        return true;
    }
    return false;
}

bool validScheme(std::string_view s) noexcept {
    if (s.empty() || s.size() > 32 || !(s[0] >= 'a' && s[0] <= 'z')) {
        return false;
    }
    for (const char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '.' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

} // namespace

bool isValidUtf8(std::string_view text) noexcept {
    const auto* s = reinterpret_cast<const unsigned char*>(text.data());
    const usize n = text.size();
    usize i = 0;
    while (i < n) {
        const unsigned char c = s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        usize len = 0;
        char32_t cp = 0;
        char32_t min = 0;
        if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1F;
            min = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0F;
            min = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07;
            min = 0x10000;
        } else {
            return false;
        }
        if (i + len > n) {
            return false;
        }
        for (usize k = 1; k < len; ++k) {
            const unsigned char cc = s[i + k];
            if ((cc & 0xC0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += len;
    }
    return true;
}

Result<void> checkPathSegment(std::string_view segment) {
    if (segment.empty()) {
        return makeError(ErrorCode::InvalidArgument, "empty path segment");
    }
    for (const char ch : segment) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F) {
            return makeError(ErrorCode::InvalidArgument, "path contains a control character", std::string(segment));
        }
        switch (ch) {
        case ':':
        case '*':
        case '?':
        case '"':
        case '<':
        case '>':
        case '|':
            return makeError(ErrorCode::InvalidArgument,
                             std::string("path contains a non-portable character '") + ch + "'", std::string(segment));
        default:
            break;
        }
    }
    if (segment.back() == '.' || segment.back() == ' ') {
        return makeError(ErrorCode::InvalidArgument, "path segment ends with '.' or ' ' (not portable)",
                         std::string(segment));
    }
    if (isReservedDeviceName(segment)) {
        return makeError(ErrorCode::InvalidArgument, "path segment is a reserved device name", std::string(segment));
    }
    return {};
}

Result<std::string> normalizeRelativePath(std::string_view relative, const SecurityLimits& limits) {
    if (relative.size() > limits.maxPathBytes) {
        return makeError(ErrorCode::OutOfRange, "path is longer than the limit", std::string(relative.substr(0, 64)) + "...");
    }
    if (!isValidUtf8(relative)) {
        return makeError(ErrorCode::InvalidArgument, "path is not valid UTF-8");
    }
    std::vector<std::string_view> parts;
    // '\' 를 '/' 로 본다
    std::string unified(relative);
    for (char& c : unified) {
        if (c == '\\') {
            c = '/';
        }
    }
    std::string_view rest = unified;
    while (!rest.empty()) {
        const usize slash = rest.find('/');
        const std::string_view seg = rest.substr(0, slash);
        rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
        if (seg.empty() || seg == ".") {
            continue;
        }
        if (seg == "..") {
            if (parts.empty()) {
                return makeError(ErrorCode::PermissionDenied, "path escapes its root ('..')", std::string(relative));
            }
            parts.pop_back();
            continue;
        }
        if (auto ok = checkPathSegment(seg); !ok) {
            return std::unexpected(ok.error());
        }
        parts.push_back(seg);
        if (parts.size() > limits.maxPathDepth) {
            return makeError(ErrorCode::OutOfRange, "path is deeper than the limit", std::string(relative));
        }
    }
    std::string out;
    out.reserve(unified.size());
    for (const auto seg : parts) {
        if (!out.empty()) {
            out.push_back('/');
        }
        out.append(seg);
    }
    return out;
}

Result<VirtualPath> VirtualPath::make(std::string_view scheme, std::string_view relative, const SecurityLimits& limits) {
    if (!validScheme(scheme)) {
        return makeError(ErrorCode::InvalidArgument, "invalid scheme (expected [a-z][a-z0-9+.-]*)", std::string(scheme));
    }
    auto rel = normalizeRelativePath(relative, limits);
    if (!rel) {
        return std::unexpected(rel.error());
    }
    VirtualPath p;
    p.m_scheme.assign(scheme);
    p.m_path = std::move(*rel);
    return p;
}

Result<VirtualPath> VirtualPath::parse(std::string_view text, const SecurityLimits& limits) {
    const usize sep = text.find("://");
    if (sep == std::string_view::npos) {
        return makeError(ErrorCode::InvalidArgument, "virtual path needs a scheme ('scheme://path')", std::string(text));
    }
    return make(text.substr(0, sep), text.substr(sep + 3), limits);
}

std::string_view VirtualPath::filename() const noexcept {
    const usize slash = m_path.rfind('/');
    return slash == std::string::npos ? std::string_view(m_path) : std::string_view(m_path).substr(slash + 1);
}

std::string VirtualPath::extension() const {
    const std::string_view name = filename();
    const usize dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return {};
    }
    std::string ext(name.substr(dot + 1));
    for (char& c : ext) {
        c = lowerAscii(c);
    }
    return ext;
}

VirtualPath VirtualPath::parent() const {
    VirtualPath p;
    p.m_scheme = m_scheme;
    const usize slash = m_path.rfind('/');
    if (slash != std::string::npos) {
        p.m_path = m_path.substr(0, slash);
    }
    return p;
}

Result<VirtualPath> VirtualPath::join(std::string_view relative, const SecurityLimits& limits) const {
    std::string combined = m_path;
    if (!combined.empty()) {
        combined.push_back('/');
    }
    combined.append(relative);
    return make(m_scheme, combined, limits);
}

bool VirtualPath::startsWith(const VirtualPath& prefix) const noexcept {
    if (m_scheme != prefix.m_scheme) {
        return false;
    }
    if (prefix.m_path.empty()) {
        return true;
    }
    if (!m_path.starts_with(prefix.m_path)) {
        return false;
    }
    return m_path.size() == prefix.m_path.size() || m_path[prefix.m_path.size()] == '/';
}

} // namespace thesoryta
