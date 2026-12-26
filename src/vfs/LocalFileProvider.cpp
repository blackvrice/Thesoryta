#include <thesoryta/vfs/LocalFileProvider.hpp>

#include <algorithm>
#include <chrono>
#include <system_error>

#include <axiontela/io/FileIo.hpp>

#include <thesoryta/vfs/RandomAccessFile.hpp>
#include <thesoryta/vfs/VirtualPath.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace fs = std::filesystem;

namespace {

std::string toUtf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path fromUtf8(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

// 길이가 같고, 다른 바이트가 모두 ASCII 대소문자 차이이거나 둘 다 ASCII 밖 (UTF-8 대소문자) 이면 참
bool caseOnlyDifference(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (usize i = 0; i < a.size(); ++i) {
        char x = a[i];
        char y = b[i];
        if (x == y) {
            continue;
        }
        if (static_cast<unsigned char>(x) >= 0x80 && static_cast<unsigned char>(y) >= 0x80) {
            continue;
        }
        if (x >= 'A' && x <= 'Z') {
            x = static_cast<char>(x - 'A' + 'a');
        }
        if (y >= 'A' && y <= 'Z') {
            y = static_cast<char>(y - 'A' + 'a');
        }
        if (x != y) {
            return false;
        }
    }
    return true;
}

i64 toUnixNs(fs::file_time_type t) {
#if defined(_LIBCPP_VERSION)
    // libc++ 에는 clock_cast 가 없다. libc++ 의 file_clock 은 Unix epoch 기준이라 경과 시간을 그대로 쓴다
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
#else
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
    return std::chrono::duration_cast<std::chrono::nanoseconds>(sys.time_since_epoch()).count();
#endif
}

class LocalFile final : public IFile {
public:
    explicit LocalFile(RandomAccessFile f) : m_file(std::move(f)) {}
    [[nodiscard]] u64 size() const noexcept override { return m_file.size(); }
    [[nodiscard]] Result<usize> readAt(u64 offset, std::span<u8> dst) const override { return m_file.readAt(offset, dst); }

private:
    RandomAccessFile m_file;
};

} // namespace

Result<std::shared_ptr<LocalFileProvider>> LocalFileProvider::create(const fs::path& root, LocalFileProviderOptions options) {
    std::error_code ec;
    fs::path abs = fs::absolute(root, ec);
    if (ec) {
        return makeSystemError(ec, "cannot make the root path absolute", axiontela::io::displayPath(root));
    }
    if (!fs::exists(abs, ec)) {
        if (!options.createRoot) {
            return makeError(ErrorCode::NotFound, "root folder does not exist", axiontela::io::displayPath(abs));
        }
        if (auto ok = axiontela::io::createDirectories(abs); !ok) {
            return std::unexpected(ok.error());
        }
    }
    if (!fs::is_directory(abs, ec)) {
        return makeError(ErrorCode::InvalidArgument, "root is not a folder", axiontela::io::displayPath(abs));
    }
    auto finalRoot = resolveFinalPath(abs);
    if (!finalRoot) {
        return std::unexpected(finalRoot.error());
    }
    return std::make_shared<LocalFileProvider>(abs.lexically_normal(), *finalRoot, std::move(options));
}

LocalFileProvider::LocalFileProvider(fs::path root, fs::path finalRoot, LocalFileProviderOptions options)
    : m_root(std::move(root)), m_finalRoot(std::move(finalRoot)), m_options(std::move(options)) {}

fs::path LocalFileProvider::join(std::string_view relative) const {
    return relative.empty() ? m_root : m_root / fromUtf8(relative);
}

Result<void> LocalFileProvider::checkFinal(const fs::path& final, std::string_view relative) const {
    const std::string rootText = toUtf8(m_finalRoot);
    const std::string finalText = toUtf8(final);
    std::string_view rest;
    if (finalText == rootText) {
        rest = {};
    } else if (finalText.size() > rootText.size() && finalText.starts_with(rootText) &&
               (finalText[rootText.size()] == '/' || rootText.ends_with('/'))) {
        rest = std::string_view(finalText).substr(rootText.size());
        if (!rest.empty() && rest.front() == '/') {
            rest.remove_prefix(1);
        }
    } else {
        return makeError(ErrorCode::PermissionDenied, "path resolves outside the mount root (link or junction)",
                         std::string(relative));
    }
    if (rest == relative) {
        return {};
    }
    if (caseOnlyDifference(rest, relative)) {
        if (m_options.enforceCase) {
            return makeError(ErrorCode::NotFound,
                             "path case does not match the file on disk ('" + std::string(rest) + "')",
                             std::string(relative));
        }
        return {};
    }
    // 루트 안의 다른 자리를 가리키는 링크
    if (!m_options.allowLinksInsideRoot) {
        return makeError(ErrorCode::PermissionDenied, "path goes through a link (links are not allowed in this mount)",
                         std::string(relative));
    }
    return {};
}

Result<FileInfo> LocalFileProvider::stat(std::string_view relative) const {
    const fs::path p = join(relative);
    auto final = resolveFinalPath(p);
    if (!final) {
        return std::unexpected(final.error());
    }
    if (auto ok = checkFinal(*final, relative); !ok) {
        return std::unexpected(ok.error());
    }
    std::error_code ec;
    const auto status = fs::status(*final, ec);
    if (ec) {
        return makeSystemError(ec, "cannot stat", std::string(relative));
    }
    FileInfo info;
    info.directory = fs::is_directory(status);
    if (!info.directory) {
        info.size = static_cast<u64>(fs::file_size(*final, ec));
        if (ec) {
            return makeSystemError(ec, "cannot read the file size", std::string(relative));
        }
    }
    const auto t = fs::last_write_time(*final, ec);
    if (!ec) {
        info.modifiedNs = toUnixNs(t);
    }
    return info;
}

Result<std::unique_ptr<IFile>> LocalFileProvider::open(std::string_view relative) const {
    auto f = RandomAccessFile::open(join(relative));
    if (!f) {
        return std::unexpected(f.error());
    }
    auto final = f->finalPath();
    if (!final) {
        return std::unexpected(final.error());
    }
    if (auto ok = checkFinal(*final, relative); !ok) {
        return std::unexpected(ok.error());
    }
    if (f->size() > m_options.limits.maxFileBytes) {
        return makeError(ErrorCode::OutOfRange, "file is larger than maxFileBytes", std::string(relative));
    }
    return std::unique_ptr<IFile>(std::make_unique<LocalFile>(std::move(*f)));
}

Result<std::vector<DirEntry>> LocalFileProvider::list(std::string_view relativeDir) const {
    const fs::path p = join(relativeDir);
    auto final = resolveFinalPath(p);
    if (!final) {
        return std::unexpected(final.error());
    }
    if (auto ok = checkFinal(*final, relativeDir); !ok) {
        return std::unexpected(ok.error());
    }
    std::error_code ec;
    if (!fs::is_directory(*final, ec)) {
        return makeError(ErrorCode::NotFound, "not a directory", std::string(relativeDir));
    }
    std::vector<DirEntry> out;
    fs::directory_iterator it(*final, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        return makeSystemError(ec, "cannot list directory", std::string(relativeDir));
    }
    for (; it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) {
            return makeSystemError(ec, "cannot list directory", std::string(relativeDir));
        }
        DirEntry e;
        e.name = toUtf8(it->path().filename());
        if (!isValidUtf8(e.name) || !checkPathSegment(e.name)) {
            continue; // 가상 경로로 부를 수 없는 이름 (이식 불가) — 목록에 넣지 않는다
        }
        std::error_code ec2;
        e.directory = it->is_directory(ec2);
        if (!e.directory) {
            e.size = static_cast<u64>(it->file_size(ec2));
        }
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
    return out;
}

Result<void> LocalFileProvider::write(std::string_view relative, std::span<const u8> bytes) {
    if (m_options.readOnly) {
        return makeError(ErrorCode::PermissionDenied, "mount is read-only", std::string(relative));
    }
    if (relative.empty()) {
        return makeError(ErrorCode::InvalidArgument, "cannot write to the mount root");
    }
    if (bytes.size() > m_options.limits.maxFileBytes) {
        return makeError(ErrorCode::OutOfRange, "file is larger than maxFileBytes", std::string(relative));
    }
    // 부모 폴더를 만들고 그 실제 경로가 루트 안인지 본다 (링크된 폴더로 밖에 쓰지 않게)
    const usize slash = relative.rfind('/');
    const std::string_view parentRel = slash == std::string_view::npos ? std::string_view{} : relative.substr(0, slash);
    const fs::path parent = join(parentRel);
    if (auto ok = axiontela::io::createDirectories(parent); !ok) {
        return std::unexpected(ok.error());
    }
    auto finalParent = resolveFinalPath(parent);
    if (!finalParent) {
        return std::unexpected(finalParent.error());
    }
    if (auto ok = checkFinal(*finalParent, parentRel); !ok) {
        return std::unexpected(ok.error());
    }
    const std::string_view name = slash == std::string_view::npos ? relative : relative.substr(slash + 1);
    const fs::path target = *finalParent / fromUtf8(name);
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(target, ec))) {
        return makeError(ErrorCode::PermissionDenied, "refusing to write through a link", std::string(relative));
    }
    return axiontela::io::writeFileAtomic(
        target, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

Result<void> LocalFileProvider::remove(std::string_view relative) {
    if (m_options.readOnly) {
        return makeError(ErrorCode::PermissionDenied, "mount is read-only", std::string(relative));
    }
    if (relative.empty()) {
        return makeError(ErrorCode::InvalidArgument, "cannot remove the mount root");
    }
    const fs::path p = join(relative);
    std::error_code ec;
    const auto st = fs::symlink_status(p, ec);
    if (ec || !fs::exists(st)) {
        return makeError(ErrorCode::NotFound, "file not found", std::string(relative));
    }
    if (!fs::is_symlink(st)) {
        auto final = resolveFinalPath(p);
        if (!final) {
            return std::unexpected(final.error());
        }
        if (auto ok = checkFinal(*final, relative); !ok) {
            return std::unexpected(ok.error());
        }
        if (fs::is_directory(st)) {
            return makeError(ErrorCode::InvalidArgument, "remove() removes files, not directories", std::string(relative));
        }
    }
    // 링크면 링크 자체만 지운다 (가리키는 대상은 건드리지 않는다)
    if (!fs::remove(p, ec) || ec) {
        return makeSystemError(ec, "cannot remove file", std::string(relative));
    }
    return {};
}

std::optional<fs::path> LocalFileProvider::osPath(std::string_view relative) const {
    return join(relative);
}

} // namespace thesoryta
