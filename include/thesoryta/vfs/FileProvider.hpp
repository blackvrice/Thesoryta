#pragma once
// 파일 저장소 인터페이스 (VFS). VirtualFileSystem 이 마운트하는 단위다.
//
// 구현: LocalFileProvider (OS 폴더) · MemoryFileProvider (메모리) · PackageFileProvider (.tpack — Package 모듈).
// 사용자 저장소 (원격 · 암호화 · 임베디드 리소스) 는 이 인터페이스를 구현해 마운트한다.
//
// 경로 인자 `relative` 는 normalizeRelativePath 로 정규화된 상대 경로 ("" = 저장소 루트) 다 — VFS 가 정규화해서 넘긴다.
// 오류 규칙: 없는 파일 = ErrorCode::NotFound (VFS 가 다음 마운트로 넘어간다). 그 밖의 오류는 그대로 사용자에게 간다.
// 스레드 안전: 구현은 모든 메서드를 여러 스레드에서 동시에 불러도 되게 만든다 (VFS 는 잠금 없이 부른다).

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct FileInfo {
    u64 size = 0;
    i64 modifiedNs = 0; // 저장소가 아는 수정 시각 (유닉스 시간 ns). 모르면 0. 캐시 유효성에 쓰지 않는다 (내용 해시를 쓴다)
    bool directory = false;
};

struct DirEntry {
    std::string name; // 단계 하나 (UTF-8)
    bool directory = false;
    u64 size = 0;
};

// 열린 파일 — 위치 지정 읽기 (Seek + Read 를 한 번에, 여러 스레드가 같은 IFile 을 동시에 읽어도 된다)
class IFile {
public:
    virtual ~IFile() = default;
    [[nodiscard]] virtual u64 size() const noexcept = 0;
    // offset 부터 dst 크기만큼. 파일 끝이면 짧게 (읽은 바이트 수). offset > size 는 OutOfRange
    [[nodiscard]] virtual Result<usize> readAt(u64 offset, std::span<u8> dst) const = 0;
    // 메모리에 이미 있는 저장소 (Memory · 매핑) 면 복사 없는 보기. 없으면 빈 span
    [[nodiscard]] virtual std::span<const u8> view() const noexcept { return {}; }
};

// readAt 을 끝까지 (짧게 읽히면 IoError)
[[nodiscard]] Result<void> readExact(const IFile& file, u64 offset, std::span<u8> dst);
// 파일 전체 (maxBytes 초과 = OutOfRange)
[[nodiscard]] Result<std::vector<u8>> readWhole(const IFile& file, u64 maxBytes);

class IFileProvider {
public:
    virtual ~IFileProvider() = default;

    [[nodiscard]] virtual std::string_view kind() const noexcept = 0; // "local" · "memory" · "package" …
    [[nodiscard]] virtual bool writable() const noexcept { return false; }

    [[nodiscard]] virtual Result<FileInfo> stat(std::string_view relative) const = 0;
    [[nodiscard]] virtual Result<std::unique_ptr<IFile>> open(std::string_view relative) const = 0;
    // 한 단계 목록 (이름 순). 디렉터리가 아니면 NotFound
    [[nodiscard]] virtual Result<std::vector<DirEntry>> list(std::string_view relativeDir) const = 0;

    virtual Result<void> write(std::string_view relative, std::span<const u8> bytes);
    virtual Result<void> remove(std::string_view relative);

    // 이 상대 경로의 OS 경로 (Local 저장소만 — Hot Reload · 도구가 쓴다). 없으면 nullopt
    [[nodiscard]] virtual std::optional<std::filesystem::path> osPath(std::string_view relative) const;

    // 패치 오버레이 삭제 표시(tombstone): true 이면 이 경로는 하위 마운트에서 숨겨진다
    [[nodiscard]] virtual bool hides(std::string_view relative) const {
        (void)relative;
        return false;
    }
    // 패치 오버레이 디렉터리 열거용: relativeDir 바로 아래에 삭제 표시된 항목 이름 목록
    [[nodiscard]] virtual std::vector<std::string> hiddenChildren(std::string_view relativeDir) const {
        (void)relativeDir;
        return {};
    }
};

} // namespace thesoryta
