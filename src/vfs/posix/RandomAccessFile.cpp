#include <thesoryta/vfs/RandomAccessFile.hpp>

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include <axiontela/io/FileIo.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

std::unexpected<Error> errnoError(std::string_view what, const std::filesystem::path& path, int err) {
    ErrorCode ec = ErrorCode::IoError;
    if (err == ENOENT || err == ENOTDIR) {
        ec = ErrorCode::NotFound;
    } else if (err == EACCES || err == EPERM) {
        ec = ErrorCode::PermissionDenied;
    }
    Error e{ec, std::string(what) + " (errno " + std::to_string(err) + ")", axiontela::io::displayPath(path),
            static_cast<i32>(err)};
    return std::unexpected(std::move(e));
}

Result<std::filesystem::path> finalPathOfFd(int fd, const std::filesystem::path& path) {
#if defined(__APPLE__)
    char buf[PATH_MAX];
    if (fcntl(fd, F_GETPATH, buf) == -1) {
        return errnoError("F_GETPATH failed", path, errno);
    }
    return std::filesystem::path(buf);
#else
#if defined(__linux__)
    // 열린 fd 의 경로 — open 과 경로 확인 사이에 링크가 바뀌어도 (TOCTOU) 실제로 연 파일의 경로다
    char buf[PATH_MAX];
    const std::string link = "/proc/self/fd/" + std::to_string(fd);
    const ssize_t n = readlink(link.c_str(), buf, sizeof(buf) - 1);
    if (n > 0) {
        return std::filesystem::path(std::string(buf, static_cast<usize>(n)));
    }
#else
    (void)fd;
#endif
    char* resolved = realpath(path.c_str(), nullptr);
    if (resolved == nullptr) {
        return errnoError("realpath failed", path, errno);
    }
    std::filesystem::path out(resolved);
    std::free(resolved); // NOLINT(cppcoreguidelines-no-malloc)
    return out;
#endif
}

} // namespace

Result<RandomAccessFile> RandomAccessFile::open(const std::filesystem::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return errnoError("cannot open file", path, errno);
    }
    struct stat st{};
    if (fstat(fd, &st) != 0) {
        const int err = errno;
        ::close(fd);
        return errnoError("cannot query file", path, err);
    }
    if (S_ISDIR(st.st_mode)) {
        ::close(fd);
        return makeError(ErrorCode::InvalidArgument, "path is a directory", axiontela::io::displayPath(path));
    }
    RandomAccessFile f;
    f.m_handle = fd;
    f.m_size = static_cast<u64>(st.st_size);
    f.m_path = path;
    return f;
}

RandomAccessFile::RandomAccessFile(RandomAccessFile&& other) noexcept
    : m_handle(other.m_handle), m_size(other.m_size), m_path(std::move(other.m_path)) {
    other.m_handle = -1;
    other.m_size = 0;
}

RandomAccessFile& RandomAccessFile::operator=(RandomAccessFile&& other) noexcept {
    if (this != &other) {
        close();
        m_handle = other.m_handle;
        m_size = other.m_size;
        m_path = std::move(other.m_path);
        other.m_handle = -1;
        other.m_size = 0;
    }
    return *this;
}

RandomAccessFile::~RandomAccessFile() {
    close();
}

bool RandomAccessFile::isOpen() const noexcept {
    return m_handle != -1;
}

void RandomAccessFile::close() noexcept {
    if (m_handle != -1) {
        ::close(static_cast<int>(m_handle));
        m_handle = -1;
    }
}

Result<usize> RandomAccessFile::readAt(u64 offset, std::span<u8> dst) const {
    if (!isOpen()) {
        return makeError(ErrorCode::InvalidArgument, "file is not open");
    }
    if (offset > m_size) {
        return makeError(ErrorCode::OutOfRange, "read offset is past the end of the file", axiontela::io::displayPath(m_path));
    }
    usize total = 0;
    while (total < dst.size()) {
        const ssize_t n = ::pread(static_cast<int>(m_handle), dst.data() + total, dst.size() - total,
                                  static_cast<off_t>(offset + total));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errnoError("read failed", m_path, errno);
        }
        if (n == 0) {
            break;
        }
        total += static_cast<usize>(n);
    }
    return total;
}

Result<std::filesystem::path> RandomAccessFile::finalPath() const {
    if (!isOpen()) {
        return makeError(ErrorCode::InvalidArgument, "file is not open");
    }
    return finalPathOfFd(static_cast<int>(m_handle), m_path);
}

Result<std::filesystem::path> resolveFinalPath(const std::filesystem::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return errnoError("cannot open path", path, errno);
    }
    auto r = finalPathOfFd(fd, path);
    ::close(fd);
    return r;
}

} // namespace thesoryta
