#include <thesoryta/cache/DiskCache.hpp>

#include <algorithm>
#include <array>
#include <cstring>

#include <axiontela/io/FileIo.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace fs = std::filesystem;

namespace {

constexpr char kMagic[8] = {'T', 'C', 'A', 'C', 'H', 'E', '\0', '\n'};
constexpr u32 kFormat = 1;
constexpr usize kHeader = 8 + 4 + 8 + 32;
constexpr std::string_view kExt = ".tcache";

void putLe(std::vector<u8>& out, u64 v, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<u8>(v >> (8 * i)));
    }
}
u64 getLe(const u8* p, int bytes) {
    u64 v = 0;
    for (int i = bytes - 1; i >= 0; --i) {
        v = (v << 8) | p[i];
    }
    return v;
}

// 파일이 올바른 항목인지 — 맞으면 payload
std::optional<std::vector<u8>> validEntry(const std::string& data, u64 maxBytes) {
    if (data.size() < kHeader || std::memcmp(data.data(), kMagic, 8) != 0) {
        return std::nullopt;
    }
    const auto* p = reinterpret_cast<const u8*>(data.data());
    if (getLe(p + 8, 4) != kFormat) {
        return std::nullopt;
    }
    const u64 size = getLe(p + 12, 8);
    if (size != data.size() - kHeader || size > maxBytes) {
        return std::nullopt;
    }
    std::vector<u8> payload(p + kHeader, p + data.size());
    ContentHash expected;
    std::memcpy(expected.bytes.data(), p + 20, 32);
    if (ContentHash::of(payload) != expected) {
        return std::nullopt;
    }
    return payload;
}

} // namespace

Result<std::unique_ptr<DiskCache>> DiskCache::open(const fs::path& root, u64 maxEntryBytes) {
    if (auto ok = axiontela::io::createDirectories(root); !ok) {
        return std::unexpected(ok.error());
    }
    return std::make_unique<DiskCache>(root, maxEntryBytes);
}

fs::path DiskCache::pathFor(const ContentHash& key) const {
    const std::string hex = key.toString();
    return m_root / hex.substr(0, 2) / (hex + std::string(kExt));
}

Result<void> DiskCache::put(const ContentHash& key, std::span<const u8> bytes) {
    if (bytes.size() > m_maxEntryBytes) {
        return makeError(ErrorCode::OutOfRange, "cache entry is larger than maxEntryBytes");
    }
    std::vector<u8> out;
    out.reserve(kHeader + bytes.size());
    out.insert(out.end(), kMagic, kMagic + 8);
    putLe(out, kFormat, 4);
    putLe(out, bytes.size(), 8);
    const auto h = ContentHash::of(bytes);
    out.insert(out.end(), h.bytes.begin(), h.bytes.end());
    out.insert(out.end(), bytes.begin(), bytes.end());
    const fs::path p = pathFor(key);
    if (auto ok = axiontela::io::createDirectories(p.parent_path()); !ok) {
        return ok;
    }
    return axiontela::io::writeFileAtomic(p, std::string_view(reinterpret_cast<const char*>(out.data()), out.size()));
}

Result<std::optional<std::vector<u8>>> DiskCache::get(const ContentHash& key) {
    const fs::path p = pathFor(key);
    std::error_code ec;
    if (!fs::exists(p, ec)) {
        return std::optional<std::vector<u8>>{};
    }
    auto data = axiontela::io::readFile(p);
    if (!data) {
        if (data.error().code == ErrorCode::NotFound) {
            return std::optional<std::vector<u8>>{};
        }
        return std::unexpected(data.error());
    }
    auto payload = validEntry(*data, m_maxEntryBytes);
    if (!payload) {
        fs::remove(p, ec); // 손상 · 반쯤 쓴 · 옛 형식 항목 — 다음에 다시 만든다
        return std::optional<std::vector<u8>>{};
    }
    return payload;
}

bool DiskCache::contains(const ContentHash& key) const {
    std::error_code ec;
    return fs::exists(pathFor(key), ec);
}

Result<void> DiskCache::remove(const ContentHash& key) {
    std::error_code ec;
    if (!fs::remove(pathFor(key), ec)) {
        if (ec) {
            return makeSystemError(ec, "cannot remove cache entry");
        }
        return makeError(ErrorCode::NotFound, "cache entry not found", key.toString());
    }
    return {};
}

Result<u64> DiskCache::verifyAll() {
    u64 removed = 0;
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(m_root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().extension() == kExt) {
            files.push_back(it->path());
        }
    }
    if (ec) {
        return makeSystemError(ec, "cannot list cache");
    }
    for (const auto& f : files) {
        auto data = axiontela::io::readFile(f);
        const auto name = f.stem().string();
        bool ok = data && validEntry(*data, m_maxEntryBytes).has_value();
        // 파일 이름이 키가 아니면 (손으로 넣은 파일) 도 지운다
        ok = ok && name.size() == 64 && ContentHash::parse(name).has_value();
        if (!ok) {
            fs::remove(f, ec);
            ++removed;
        }
    }
    return removed;
}

Result<u64> DiskCache::cleanup(u64 maxBytes) {
    struct File {
        fs::path path;
        u64 size;
        fs::file_time_type time;
    };
    std::vector<File> files;
    u64 total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(m_root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().extension() == kExt) {
            const u64 size = it->file_size(ec);
            files.push_back({it->path(), size, it->last_write_time(ec)});
            total += size;
        }
    }
    if (ec) {
        return makeSystemError(ec, "cannot list cache");
    }
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.time < b.time; });
    u64 removed = 0;
    for (const auto& f : files) {
        if (total <= maxBytes) {
            break;
        }
        if (fs::remove(f.path, ec)) {
            total -= f.size;
            removed += f.size;
        }
    }
    return removed;
}

Result<DiskCacheStats> DiskCache::stats() const {
    DiskCacheStats s;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(m_root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().extension() == kExt) {
            ++s.entries;
            s.bytes += it->file_size(ec);
        }
    }
    if (ec) {
        return makeSystemError(ec, "cannot list cache");
    }
    return s;
}

} // namespace thesoryta
