#include <thesoryta/vfs/FileProvider.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

Result<void> readExact(const IFile& file, u64 offset, std::span<u8> dst) {
    usize done = 0;
    while (done < dst.size()) {
        auto n = file.readAt(offset + done, dst.subspan(done));
        if (!n) {
            return std::unexpected(n.error());
        }
        if (*n == 0) {
            return makeError(ErrorCode::IoError, "unexpected end of file");
        }
        done += *n;
    }
    return {};
}

Result<std::vector<u8>> readWhole(const IFile& file, u64 maxBytes) {
    const u64 size = file.size();
    if (size > maxBytes) {
        return makeError(ErrorCode::OutOfRange,
                         "file is larger than the limit (" + std::to_string(size) + " > " + std::to_string(maxBytes) + ")");
    }
    if (size > static_cast<u64>(SIZE_MAX)) {
        return makeError(ErrorCode::OutOfMemory, "file does not fit in memory");
    }
    std::vector<u8> out(static_cast<usize>(size));
    if (auto ok = readExact(file, 0, out); !ok) {
        return std::unexpected(ok.error());
    }
    return out;
}

Result<void> IFileProvider::write(std::string_view relative, std::span<const u8>) {
    return makeError(ErrorCode::PermissionDenied, "file provider is read-only", std::string(relative));
}

Result<void> IFileProvider::remove(std::string_view relative) {
    return makeError(ErrorCode::PermissionDenied, "file provider is read-only", std::string(relative));
}

std::optional<std::filesystem::path> IFileProvider::osPath(std::string_view) const {
    return std::nullopt;
}

} // namespace thesoryta
