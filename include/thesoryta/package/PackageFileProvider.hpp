#pragma once
// .tpack 을 VFS 에 마운트하는 저장소 (Package). 읽기 전용.
//
//   auto pack = thesoryta::PackageReader::open("game.tpack");
//   vfs.mount("assets://", std::make_shared<thesoryta::PackageFileProvider>(*pack), {.priority = 10});
//
// open() 이 돌려주는 IFile 의 readAt 은 그 범위의 청크만 읽고 확인한다 (큰 에셋도 통째로 올리지 않는다).
// 패치 패키지의 삭제 표시 (removed) 는 NotFound 로 보인다 — 아래 마운트로 넘어가지 않게 하려면
// 패치를 base 와 합친 결과를 쓰거나, 삭제 표시를 hides() 로 확인한다.
// 스레드 안전: PackageReader 가 읽기 전용이므로 모든 메서드를 동시에 불러도 된다.

#include <memory>

#include <thesoryta/package/Package.hpp>
#include <thesoryta/vfs/FileProvider.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

class PackageFileProvider final : public IFileProvider {
public:
    explicit PackageFileProvider(std::shared_ptr<const PackageReader> reader) noexcept : m_reader(std::move(reader)) {}

    [[nodiscard]] const PackageReader& reader() const noexcept { return *m_reader; }
    [[nodiscard]] std::string_view kind() const noexcept override { return "package"; }
    [[nodiscard]] Result<FileInfo> stat(std::string_view relative) const override;
    [[nodiscard]] Result<std::unique_ptr<IFile>> open(std::string_view relative) const override;
    [[nodiscard]] Result<std::vector<DirEntry>> list(std::string_view relativeDir) const override;
    // 이 경로가 패치의 삭제 표시인가 (VFS 오버레이가 하위 마운트를 가리는 데 쓴다)
    [[nodiscard]] bool hides(std::string_view relative) const override;
    [[nodiscard]] std::vector<std::string> hiddenChildren(std::string_view relativeDir) const override;

private:
    std::shared_ptr<const PackageReader> m_reader;
};

} // namespace thesoryta
