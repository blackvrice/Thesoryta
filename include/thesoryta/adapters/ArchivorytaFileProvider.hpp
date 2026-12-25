#pragma once
// Thesoryta <-> Archivoryta VFS 마운트 어댑터 (선택적 헤더 전용 어댑터).
//
// ZIP / TAR / TAR.GZ / TAR.ZST / TAR.LZ4 아카이브를 Thesoryta VirtualFileSystem 에 읽기 전용으로 마운트한다.
//   auto reader = archivoryta::ArchiveReader::open("assets.zip");
//   auto provider = std::make_shared<thesoryta::adapters::ArchivorytaFileProvider>(std::move(*reader));
//   vfs.mount("pack://", provider, {.readOnly = true, .name = "assets.zip"});
//
// 스레드 안전: ArchiveReader 접근을 내부 뮤텍스로 보호하며, 열린 IFile 은 불변 메모리 스냅샷으로
// 여러 스레드에서 잠금 없이 동시 readAt / view 호출이 가능하다.

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <archivoryta/Archivoryta.hpp>
#include <thesoryta/vfs/FileProvider.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::adapters {

namespace detail {

class ArchiveMemoryFile final : public IFile {
public:
    explicit ArchiveMemoryFile(std::vector<std::byte> bytes) noexcept : m_bytes(std::move(bytes)) {}

    [[nodiscard]] u64 size() const noexcept override { return static_cast<u64>(m_bytes.size()); }

    [[nodiscard]] Result<usize> readAt(u64 offset, std::span<u8> dst) const override {
        if (offset > m_bytes.size()) {
            return std::unexpected(makeError(ErrorCode::OutOfRange, "ArchiveMemoryFile: offset out of range"));
        }
        const usize avail = m_bytes.size() - static_cast<usize>(offset);
        const usize toCopy = std::min(avail, dst.size());
        if (toCopy > 0) {
            std::memcpy(dst.data(), m_bytes.data() + static_cast<usize>(offset), toCopy);
        }
        return toCopy;
    }

    [[nodiscard]] std::span<const u8> view() const noexcept override {
        return {reinterpret_cast<const u8*>(m_bytes.data()), m_bytes.size()};
    }

private:
    std::vector<std::byte> m_bytes;
};

[[nodiscard]] inline std::string normalizeArchiveRelPath(std::string_view p) {
    std::string out(p);
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

} // namespace detail

class ArchivorytaFileProvider final : public IFileProvider {
public:
    explicit ArchivorytaFileProvider(archivoryta::ArchiveReader reader) noexcept : m_reader(std::move(reader)) {}

    [[nodiscard]] std::string_view kind() const noexcept override { return "archivoryta"; }
    [[nodiscard]] bool writable() const noexcept override { return false; }

    [[nodiscard]] Result<FileInfo> stat(std::string_view relative) const override {
        const std::string key = detail::normalizeArchiveRelPath(relative);
        const std::lock_guard lock(m_mutex);
        if (key.empty()) {
            return FileInfo{.size = 0, .modifiedNs = 0, .directory = true};
        }
        if (const auto* entry = m_reader.find(key); entry != nullptr) {
            const bool isDir = (entry->type == archivoryta::EntryType::Directory);
            return FileInfo{.size = isDir ? 0u : entry->uncompressedSize, .modifiedNs = 0, .directory = isDir};
        }
        if (m_reader.isDirectory(key)) {
            return FileInfo{.size = 0, .modifiedNs = 0, .directory = true};
        }
        return std::unexpected(makeError(ErrorCode::NotFound, "ArchivorytaFileProvider: entry not found"));
    }

    [[nodiscard]] Result<std::unique_ptr<IFile>> open(std::string_view relative) const override {
        const std::string key = detail::normalizeArchiveRelPath(relative);
        const std::lock_guard lock(m_mutex);
        if (key.empty() || !m_reader.exists(key) || m_reader.isDirectory(key)) {
            return std::unexpected(makeError(ErrorCode::NotFound, "ArchivorytaFileProvider: file not found"));
        }
        auto data = m_reader.readEntry(key);
        if (!data) {
            return std::unexpected(makeError(ErrorCode::IoError, data.error().describe()));
        }
        return std::make_unique<detail::ArchiveMemoryFile>(std::move(*data));
    }

    [[nodiscard]] Result<std::vector<DirEntry>> list(std::string_view relativeDir) const override {
        const std::string prefix = detail::normalizeArchiveRelPath(relativeDir);
        const std::lock_guard lock(m_mutex);
        if (!prefix.empty() && !m_reader.isDirectory(prefix)) {
            return std::unexpected(makeError(ErrorCode::NotFound, "ArchivorytaFileProvider: directory not found"));
        }

        const std::string matchPrefix = prefix.empty() ? std::string{} : (prefix + "/");
        std::map<std::string, DirEntry> children;
        for (const auto& entry : m_reader.entries()) {
            const std::string norm = detail::normalizeArchiveRelPath(entry.path);
            if (norm.empty()) {
                continue;
            }
            if (!matchPrefix.empty() && !norm.starts_with(matchPrefix)) {
                continue;
            }
            const std::string_view tail = std::string_view(norm).substr(matchPrefix.size());
            if (tail.empty()) {
                continue;
            }
            const auto slash = tail.find('/');
            if (slash == std::string_view::npos) {
                const bool isDir = (entry.type == archivoryta::EntryType::Directory);
                auto& item = children[std::string(tail)];
                item.name = std::string(tail);
                item.directory = item.directory || isDir;
                if (!item.directory) {
                    item.size = entry.uncompressedSize;
                }
            } else {
                const std::string dirName(tail.substr(0, slash));
                auto& item = children[dirName];
                item.name = dirName;
                item.directory = true;
                item.size = 0;
            }
        }

        std::vector<DirEntry> out;
        out.reserve(children.size());
        for (auto& [_, item] : children) {
            out.push_back(std::move(item));
        }
        return out;
    }

private:
    mutable std::mutex m_mutex;
    archivoryta::ArchiveReader m_reader;
};

} // namespace thesoryta::inline THESORYTA_ABI_NAMESPACE::adapters
