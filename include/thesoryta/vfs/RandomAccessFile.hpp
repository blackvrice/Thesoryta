#pragma once
// OS 파일의 위치 지정 읽기 (VFS). Windows: ReadFile + OVERLAPPED 오프셋, POSIX: pread — 파일 위치를 공유하지 않으므로
// 여러 스레드가 같은 객체로 동시에 읽어도 된다 (seek 경쟁 없음). 큰 파일 (> 4 GiB) 을 다룬다.
//
//   auto f = thesoryta::RandomAccessFile::open("game.tpack");
//   std::vector<u8> header(64); auto n = f->readAt(0, header);
//
// 열려 있는 동안 파일 크기는 open 때의 값이다 (size()). 실제 파일이 줄어들면 readAt 이 짧게 읽힌다.

#include <cstdint>
#include <filesystem>
#include <span>

#include <thesoryta/vfs/FileProvider.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

class RandomAccessFile final : public IFile {
public:
    [[nodiscard]] static Result<RandomAccessFile> open(const std::filesystem::path& path);

    RandomAccessFile() = default;
    RandomAccessFile(RandomAccessFile&& other) noexcept;
    RandomAccessFile& operator=(RandomAccessFile&& other) noexcept;
    RandomAccessFile(const RandomAccessFile&) = delete;
    RandomAccessFile& operator=(const RandomAccessFile&) = delete;
    ~RandomAccessFile() override;

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] u64 size() const noexcept override { return m_size; }
    [[nodiscard]] Result<usize> readAt(u64 offset, std::span<u8> dst) const override;
    // 열린 핸들의 실제 경로 (심볼릭 링크를 푼 경로, 디스크의 대소문자). Windows: GetFinalPathNameByHandleW,
    // macOS: F_GETPATH, Linux: /proc/self/fd 또는 realpath
    [[nodiscard]] Result<std::filesystem::path> finalPath() const;

    void close() noexcept;

private:
    std::intptr_t m_handle = -1;
    u64 m_size = 0;
    std::filesystem::path m_path;
};

// 존재하는 파일 · 디렉터리의 실제 경로 (심볼릭 링크를 푼 경로, 디스크의 대소문자)
[[nodiscard]] Result<std::filesystem::path> resolveFinalPath(const std::filesystem::path& path);

} // namespace thesoryta
