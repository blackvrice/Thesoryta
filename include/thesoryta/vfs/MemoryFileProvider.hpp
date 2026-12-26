#pragma once
// 메모리 저장소 (VFS). 테스트 · 절차적 생성 데이터 · 임베디드 리소스 (실행 파일에 넣은 바이트) · 다운로드 결과.
//
//   auto mem = std::make_shared<thesoryta::MemoryFileProvider>();
//   mem->add("config/game.json", bytes);            // 상대 경로 (정규화한다)
//   vfs.mount("engine://", mem, {.readOnly = true});
//
// open() 이 돌려주는 IFile 은 그 순간의 내용 (스냅숏) 을 잡는다 — 그 뒤 write · remove 가 열린 파일을 바꾸지 않는다.
// 디렉터리는 파일 경로에서 저절로 생긴다 (빈 디렉터리는 없다).
// 스레드 안전: 모든 메서드가 내부 잠금으로 동시 호출을 허용한다.

#include <functional>
#include <map>
#include <memory>
#include <shared_mutex>
#include <span>
#include <string>
#include <vector>

#include <thesoryta/vfs/FileProvider.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

class MemoryFileProvider final : public IFileProvider {
public:
    explicit MemoryFileProvider(bool writable = true) noexcept : m_writable(writable) {}

    // 쓰기 금지 저장소에도 채워 넣을 수 있다 (만드는 쪽의 초기화)
    Result<void> add(std::string_view relative, std::span<const u8> bytes);
    Result<void> add(std::string_view relative, std::string_view text);
    // 복사 없이 공유 (임베디드 리소스 — 수명은 shared_ptr 가)
    Result<void> addShared(std::string_view relative, std::shared_ptr<const std::vector<u8>> bytes);
    [[nodiscard]] usize fileCount() const;

    [[nodiscard]] std::string_view kind() const noexcept override { return "memory"; }
    [[nodiscard]] bool writable() const noexcept override { return m_writable; }
    [[nodiscard]] Result<FileInfo> stat(std::string_view relative) const override;
    [[nodiscard]] Result<std::unique_ptr<IFile>> open(std::string_view relative) const override;
    [[nodiscard]] Result<std::vector<DirEntry>> list(std::string_view relativeDir) const override;
    Result<void> write(std::string_view relative, std::span<const u8> bytes) override;
    Result<void> remove(std::string_view relative) override;

private:
    struct Entry {
        std::shared_ptr<const std::vector<u8>> bytes;
        i64 modifiedNs = 0;
    };
    Result<void> put(std::string_view relative, std::shared_ptr<const std::vector<u8>> bytes);

    bool m_writable;
    mutable std::shared_mutex m_mutex;
    std::map<std::string, Entry, std::less<>> m_files; // 정규화한 상대 경로 → 내용
    i64 m_clock = 0;                                    // 쓸 때마다 오르는 가짜 수정 시각
};

} // namespace thesoryta
