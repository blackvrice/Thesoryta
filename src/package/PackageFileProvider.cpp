#include <thesoryta/package/PackageFileProvider.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

class PackageFile final : public IFile {
public:
    PackageFile(std::shared_ptr<const PackageReader> reader, const PackageEntry* entry) noexcept
        : m_reader(std::move(reader)), m_entry(entry) {}

    [[nodiscard]] u64 size() const noexcept override { return m_entry->size; }
    [[nodiscard]] Result<usize> readAt(u64 offset, std::span<u8> dst) const override {
        return m_reader->readRange(*m_entry, offset, dst);
    }

private:
    std::shared_ptr<const PackageReader> m_reader; // 엔트리 포인터의 수명을 지킨다
    const PackageEntry* m_entry;
};

} // namespace

Result<FileInfo> PackageFileProvider::stat(std::string_view relative) const {
    if (const PackageEntry* e = m_reader->find(relative); e != nullptr && !e->removed) {
        return FileInfo{e->size, 0, false};
    }
    if (m_reader->isDirectory(relative)) {
        return FileInfo{0, 0, true};
    }
    return makeError(ErrorCode::NotFound, "no such file in package", std::string(relative));
}

Result<std::unique_ptr<IFile>> PackageFileProvider::open(std::string_view relative) const {
    const PackageEntry* e = m_reader->find(relative);
    if (e == nullptr || e->removed) {
        return makeError(ErrorCode::NotFound, "no such file in package", std::string(relative));
    }
    return std::unique_ptr<IFile>(std::make_unique<PackageFile>(m_reader, e));
}

Result<std::vector<DirEntry>> PackageFileProvider::list(std::string_view relativeDir) const {
    if (!m_reader->isDirectory(relativeDir)) {
        return makeError(ErrorCode::NotFound, "no such directory in package", std::string(relativeDir));
    }
    std::vector<DirEntry> out;
    for (auto& [name, entry] : m_reader->listDirectory(relativeDir)) {
        out.push_back(DirEntry{std::move(name), entry == nullptr, entry != nullptr ? entry->size : 0});
    }
    return out;
}

bool PackageFileProvider::hides(std::string_view relative) const {
    const PackageEntry* e = m_reader->find(relative);
    return e != nullptr && e->removed;
}

std::vector<std::string> PackageFileProvider::hiddenChildren(std::string_view relativeDir) const {
    return m_reader->listRemovedInDirectory(relativeDir);
}

} // namespace thesoryta
