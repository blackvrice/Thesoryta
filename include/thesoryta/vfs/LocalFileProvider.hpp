#pragma once
// OS 폴더 저장소 (VFS).
//
// 보안: 모든 접근은 루트 폴더 안이어야 한다.
//   - 가상 경로의 ".." 는 VirtualPath 정규화가 막는다.
//   - 심볼릭 링크 · 정션으로 루트 밖을 가리키는 파일은 PermissionDenied (열린 핸들의 실제 경로로 확인 — 확인과 사용 사이에
//     링크가 바뀌어도 실제로 연 파일을 본다). allowLinksInsideRoot = false 면 루트 안을 가리키는 링크도 거절한다.
// 대소문자: enforceCase (기본 켬) — 대소문자를 구분하지 않는 파일 시스템 (Windows NTFS · macOS APFS 기본) 에서도
//   디스크의 이름과 대소문자가 정확히 같아야 연다. "Player.png" 로 만든 프로젝트가 Linux 에서만 깨지는 일을 막는다.
//
//   auto assets = std::make_shared<thesoryta::LocalFileProvider>("./project/assets");
//   vfs.mount("assets://", assets);
//
// 스레드 안전: 모든 메서드를 여러 스레드에서 동시에 불러도 된다 (내부 상태는 생성 뒤 읽기 전용).

#include <filesystem>

#include <thesoryta/core/Limits.hpp>
#include <thesoryta/vfs/FileProvider.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct LocalFileProviderOptions {
    bool readOnly = true;
    bool enforceCase = true;
    bool allowLinksInsideRoot = true;
    bool createRoot = false; // 루트 폴더가 없으면 만든다 (쓰기 저장소 · 캐시)
    SecurityLimits limits{};
};

class LocalFileProvider final : public IFileProvider {
public:
    // 루트가 없으면 (createRoot 가 아니면) 오류 — 생성자는 실패하지 않게 create 를 쓴다
    [[nodiscard]] static Result<std::shared_ptr<LocalFileProvider>> create(const std::filesystem::path& root,
                                                                           LocalFileProviderOptions options = {});

    [[nodiscard]] std::string_view kind() const noexcept override { return "local"; }
    [[nodiscard]] bool writable() const noexcept override { return !m_options.readOnly; }
    [[nodiscard]] Result<FileInfo> stat(std::string_view relative) const override;
    [[nodiscard]] Result<std::unique_ptr<IFile>> open(std::string_view relative) const override;
    [[nodiscard]] Result<std::vector<DirEntry>> list(std::string_view relativeDir) const override;
    Result<void> write(std::string_view relative, std::span<const u8> bytes) override;
    Result<void> remove(std::string_view relative) override;
    [[nodiscard]] std::optional<std::filesystem::path> osPath(std::string_view relative) const override;

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return m_root; }

    // create() 를 쓴다 (make_shared 를 위해 공개)
    LocalFileProvider(std::filesystem::path root, std::filesystem::path finalRoot, LocalFileProviderOptions options);

private:
    [[nodiscard]] std::filesystem::path join(std::string_view relative) const;
    // 실제 경로 final 이 relative 를 연 결과로 허용되는가
    [[nodiscard]] Result<void> checkFinal(const std::filesystem::path& final, std::string_view relative) const;

    std::filesystem::path m_root;      // 사용자가 준 경로 (절대 경로로)
    std::filesystem::path m_finalRoot; // 링크를 푼 실제 경로
    LocalFileProviderOptions m_options;
};

} // namespace thesoryta
