#include <thesoryta/vfs/MemoryFileProvider.hpp>

#include <algorithm>
#include <cstring>
#include <functional>
#include <mutex>
#include <set>

#include <thesoryta/vfs/VirtualPath.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

class MemoryFile final : public IFile {
public:
    explicit MemoryFile(std::shared_ptr<const std::vector<u8>> bytes) : m_bytes(std::move(bytes)) {}
    [[nodiscard]] u64 size() const noexcept override { return m_bytes->size(); }
    [[nodiscard]] Result<usize> readAt(u64 offset, std::span<u8> dst) const override {
        if (offset > m_bytes->size()) {
            return makeError(ErrorCode::OutOfRange, "read offset is past the end of the file");
        }
        const usize n = std::min<usize>(dst.size(), m_bytes->size() - static_cast<usize>(offset));
        if (n > 0) {
            std::memcpy(dst.data(), m_bytes->data() + offset, n);
        }
        return n;
    }
    [[nodiscard]] std::span<const u8> view() const noexcept override { return *m_bytes; }

private:
    std::shared_ptr<const std::vector<u8>> m_bytes;
};

} // namespace

Result<void> MemoryFileProvider::put(std::string_view relative, std::shared_ptr<const std::vector<u8>> bytes) {
    auto rel = normalizeRelativePath(relative);
    if (!rel) {
        return std::unexpected(rel.error());
    }
    if (rel->empty()) {
        return makeError(ErrorCode::InvalidArgument, "file path is empty");
    }
    std::unique_lock lock(m_mutex);
    // 파일과 같은 이름의 디렉터리 (또는 그 반대) 를 만들지 않는다
    const std::string dirPrefix = *rel + "/";
    const auto it = m_files.lower_bound(dirPrefix);
    if (it != m_files.end() && it->first.starts_with(dirPrefix)) {
        return makeError(ErrorCode::AlreadyExists, "a directory with this name exists", *rel);
    }
    for (usize slash = rel->find('/'); slash != std::string::npos; slash = rel->find('/', slash + 1)) {
        if (m_files.contains(std::string_view(*rel).substr(0, slash))) {
            return makeError(ErrorCode::AlreadyExists, "a parent path is a file", *rel);
        }
    }
    m_files[*rel] = Entry{std::move(bytes), ++m_clock};
    return {};
}

Result<void> MemoryFileProvider::add(std::string_view relative, std::span<const u8> bytes) {
    return put(relative, std::make_shared<const std::vector<u8>>(bytes.begin(), bytes.end()));
}

Result<void> MemoryFileProvider::add(std::string_view relative, std::string_view text) {
    const auto* p = reinterpret_cast<const u8*>(text.data());
    return put(relative, std::make_shared<const std::vector<u8>>(p, p + text.size()));
}

Result<void> MemoryFileProvider::addShared(std::string_view relative, std::shared_ptr<const std::vector<u8>> bytes) {
    if (!bytes) {
        return makeError(ErrorCode::InvalidArgument, "null buffer");
    }
    return put(relative, std::move(bytes));
}

usize MemoryFileProvider::fileCount() const {
    std::shared_lock lock(m_mutex);
    return m_files.size();
}

Result<FileInfo> MemoryFileProvider::stat(std::string_view relative) const {
    std::shared_lock lock(m_mutex);
    if (const auto it = m_files.find(relative); it != m_files.end()) {
        return FileInfo{it->second.bytes->size(), it->second.modifiedNs, false};
    }
    const std::string prefix = relative.empty() ? std::string{} : std::string(relative) + "/";
    const auto it = m_files.lower_bound(prefix);
    if (relative.empty() || (it != m_files.end() && it->first.starts_with(prefix))) {
        return FileInfo{0, 0, true};
    }
    return makeError(ErrorCode::NotFound, "file not found", std::string(relative));
}

Result<std::unique_ptr<IFile>> MemoryFileProvider::open(std::string_view relative) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_files.find(relative);
    if (it == m_files.end()) {
        return makeError(ErrorCode::NotFound, "file not found", std::string(relative));
    }
    return std::unique_ptr<IFile>(std::make_unique<MemoryFile>(it->second.bytes));
}

Result<std::vector<DirEntry>> MemoryFileProvider::list(std::string_view relativeDir) const {
    std::shared_lock lock(m_mutex);
    const std::string prefix = relativeDir.empty() ? std::string{} : std::string(relativeDir) + "/";
    std::vector<DirEntry> out;
    std::set<std::string, std::less<>> dirs;
    for (auto it = m_files.lower_bound(prefix); it != m_files.end() && it->first.starts_with(prefix); ++it) {
        const std::string_view rest = std::string_view(it->first).substr(prefix.size());
        const usize slash = rest.find('/');
        if (slash == std::string_view::npos) {
            out.push_back(DirEntry{std::string(rest), false, it->second.bytes->size()});
        } else {
            dirs.emplace(rest.substr(0, slash));
        }
    }
    if (out.empty() && dirs.empty() && !relativeDir.empty()) {
        return makeError(ErrorCode::NotFound, "not a directory", std::string(relativeDir));
    }
    for (const auto& d : dirs) {
        out.push_back(DirEntry{d, true, 0});
    }
    std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
    return out;
}

Result<void> MemoryFileProvider::write(std::string_view relative, std::span<const u8> bytes) {
    if (!m_writable) {
        return makeError(ErrorCode::PermissionDenied, "mount is read-only", std::string(relative));
    }
    return add(relative, bytes);
}

Result<void> MemoryFileProvider::remove(std::string_view relative) {
    if (!m_writable) {
        return makeError(ErrorCode::PermissionDenied, "mount is read-only", std::string(relative));
    }
    std::unique_lock lock(m_mutex);
    const auto it = m_files.find(relative);
    if (it == m_files.end()) {
        return makeError(ErrorCode::NotFound, "file not found", std::string(relative));
    }
    m_files.erase(it);
    return {};
}

} // namespace thesoryta
