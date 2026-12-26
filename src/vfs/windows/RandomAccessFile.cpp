#include <thesoryta/vfs/RandomAccessFile.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <axiontela/io/FileIo.hpp>

#include <algorithm>
#include <limits>
#include <string>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

HANDLE asHandle(std::intptr_t h) noexcept {
    return reinterpret_cast<HANDLE>(h); // NOLINT(performance-no-int-to-ptr)
}

std::unexpected<Error> lastError(std::string_view what, const std::filesystem::path& path) {
    const DWORD code = GetLastError();
    ErrorCode ec = ErrorCode::IoError;
    if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND || code == ERROR_INVALID_NAME) {
        ec = ErrorCode::NotFound;
    } else if (code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION) {
        ec = ErrorCode::PermissionDenied;
    }
    Error e{ec, std::string(what) + " (Windows error " + std::to_string(code) + ")", axiontela::io::displayPath(path),
            static_cast<i32>(code)};
    return std::unexpected(std::move(e));
}

Result<std::filesystem::path> finalPathOf(HANDLE h, const std::filesystem::path& path) {
    std::wstring buf(512, L'\0');
    for (int attempt = 0; attempt < 4; ++attempt) {
        const DWORD n = GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED);
        if (n == 0) {
            return lastError("GetFinalPathNameByHandleW failed", path);
        }
        if (n < buf.size()) {
            buf.resize(n);
            // \\?\C:\x → C:\x,  \\?\UNC\srv\share → \\srv\share
            if (buf.starts_with(L"\\\\?\\UNC\\")) {
                buf = L"\\\\" + buf.substr(8);
            } else if (buf.starts_with(L"\\\\?\\")) {
                buf = buf.substr(4);
            }
            return std::filesystem::path(buf);
        }
        buf.assign(n + 1, L'\0');
    }
    return makeError(ErrorCode::IoError, "final path is too long", axiontela::io::displayPath(path));
}

} // namespace

Result<RandomAccessFile> RandomAccessFile::open(const std::filesystem::path& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return lastError("cannot open file", path);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info)) {
        auto err = lastError("cannot query file", path);
        CloseHandle(h);
        return err;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        CloseHandle(h);
        return makeError(ErrorCode::InvalidArgument, "path is a directory", axiontela::io::displayPath(path));
    }
    RandomAccessFile f;
    f.m_handle = reinterpret_cast<std::intptr_t>(h);
    f.m_size = (static_cast<u64>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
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
        CloseHandle(asHandle(m_handle));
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
        const usize want = std::min<usize>(dst.size() - total, std::numeric_limits<DWORD>::max() / 2);
        OVERLAPPED ov{};
        const u64 at = offset + total;
        ov.Offset = static_cast<DWORD>(at & 0xFFFF'FFFFu);
        ov.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD got = 0;
        if (!ReadFile(asHandle(m_handle), dst.data() + total, static_cast<DWORD>(want), &got, &ov)) {
            if (GetLastError() == ERROR_HANDLE_EOF) {
                break;
            }
            return lastError("read failed", m_path);
        }
        if (got == 0) {
            break;
        }
        total += got;
    }
    return total;
}

Result<std::filesystem::path> RandomAccessFile::finalPath() const {
    if (!isOpen()) {
        return makeError(ErrorCode::InvalidArgument, "file is not open");
    }
    return finalPathOf(asHandle(m_handle), m_path);
}

Result<std::filesystem::path> resolveFinalPath(const std::filesystem::path& path) {
    // FILE_FLAG_BACKUP_SEMANTICS: 디렉터리도 연다. 읽기 권한 없이 속성만
    HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return lastError("cannot open path", path);
    }
    auto r = finalPathOf(h, path);
    CloseHandle(h);
    return r;
}

} // namespace thesoryta
