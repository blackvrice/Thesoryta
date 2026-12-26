#pragma once
// 가상 파일 시스템 (VFS). 여러 저장소를 "scheme://" 이름 공간 하나로 묶는다. docs/ARCHITECTURE.md 5장.
//
//   thesoryta::VirtualFileSystem vfs;
//   vfs.mount("assets://", *LocalFileProvider::create("./project/assets"));
//   vfs.mount("assets://", *LocalFileProvider::create("./mods/hd"), {.priority = 10}); // 같은 경로면 이쪽이 이긴다
//   vfs.mount("engine://shaders", memoryProvider, {.readOnly = true});
//   vfs.addAlias("tex", "assets://textures");                                         // tex://a.png = assets://textures/a.png
//   auto bytes = vfs.readAll("assets://textures/player.png");
//
// 마운트 충돌 규칙 (읽기): 경로를 담는 마운트 (마운트 지점이 경로의 단계 단위 접두사) 를 다음 순서로 본다 —
//   1. priority 가 큰 것  2. 마운트 지점이 긴 (더 구체적인) 것  3. 나중에 마운트한 것
//   처음으로 그 파일을 가진 마운트가 이긴다 (오버레이). 한 마운트가 NotFound 이외의 오류 (권한 · I/O · 링크 탈출) 를 내면
//   다음 마운트로 넘어가지 않고 그 오류를 돌려준다 — 조용히 다른 파일을 읽지 않는다.
// 쓰기: 같은 순서에서 처음 만나는 쓰기 가능 마운트 (readOnly 가 아니고 저장소가 writable).
// 목록: 모든 마운트의 합집합. 같은 이름은 우선순위가 높은 마운트의 항목.
//
// 스레드 안전: 모든 메서드를 여러 스레드에서 동시에 불러도 된다. 마운트 표는 읽기-쓰기 잠금으로 보호되고, 읽기는 저장소를
// 잡은 (shared_ptr) 뒤 잠금 밖에서 한다 — 읽는 중에 unmount 해도 그 읽기는 끝까지 안전하다.

#include <atomic>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

#include <axiontela/collections/SmallVector.hpp>

#include <thesoryta/core/Limits.hpp>
#include <thesoryta/vfs/FileProvider.hpp>
#include <thesoryta/vfs/VirtualPath.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct MountId {
    u64 value = 0;
    [[nodiscard]] constexpr bool valid() const noexcept { return value != 0; }
    friend constexpr bool operator==(const MountId&, const MountId&) noexcept = default;
};

struct MountOptions {
    i32 priority = 0;
    bool readOnly = false; // 저장소가 쓰기 가능해도 이 마운트로는 쓰지 않는다
    std::string name{};      // 진단용 이름 ("base package" · "hd mod")
};

struct MountInfo {
    MountId id;
    VirtualPath mountPoint;
    MountOptions options;
    std::string providerKind;
};

// 경로를 실제로 담당하는 마운트
struct ResolvedPath {
    VirtualPath path;    // 별칭을 푼 경로
    MountId mount;
    std::string relative; // 저장소 안의 상대 경로
    std::shared_ptr<IFileProvider> provider;
};

struct DirListing {
    VirtualPath path;
    bool directory = false;
    u64 size = 0;
};

class VirtualFileSystem {
public:
    explicit VirtualFileSystem(SecurityLimits limits = {}) : m_limits(limits) {}

    // mountPoint: "assets://" 또는 "assets://sub/dir"
    [[nodiscard]] Result<MountId> mount(std::string_view mountPoint, std::shared_ptr<IFileProvider> provider,
                                        MountOptions options = {});
    Result<void> unmount(MountId id);
    [[nodiscard]] std::vector<MountInfo> mounts() const;

    // aliasScheme:// 를 target (가상 경로) 으로 바꿔 읽는다. 별칭의 별칭은 8 단계까지
    Result<void> addAlias(std::string_view aliasScheme, std::string_view target);
    Result<void> removeAlias(std::string_view aliasScheme);

    // 별칭을 풀고 정규화한다
    [[nodiscard]] Result<VirtualPath> canonical(std::string_view path) const;
    [[nodiscard]] Result<ResolvedPath> resolve(std::string_view path) const; // 읽기 기준 (파일 · 디렉터리가 있는 마운트)
    [[nodiscard]] Result<FileInfo> stat(std::string_view path) const;
    [[nodiscard]] bool exists(std::string_view path) const;
    [[nodiscard]] Result<std::unique_ptr<IFile>> open(std::string_view path) const;
    [[nodiscard]] Result<std::vector<u8>> readAll(std::string_view path) const;
    [[nodiscard]] Result<std::string> readText(std::string_view path) const;
    // 부분 읽기 (범위가 파일 밖이면 OutOfRange)
    [[nodiscard]] Result<std::vector<u8>> readRange(std::string_view path, u64 offset, u64 size) const;
    // 한 단계 (recursive = 하위 폴더 전부, 깊이는 maxPathDepth 까지)
    [[nodiscard]] Result<std::vector<DirListing>> list(std::string_view dir, bool recursive = false) const;
    Result<void> write(std::string_view path, std::span<const u8> bytes);
    Result<void> writeText(std::string_view path, std::string_view text);
    Result<void> remove(std::string_view path);

    [[nodiscard]] const SecurityLimits& limits() const noexcept { return m_limits; }
    // 마운트 추가/해제 · 별칭 변경마다 증가한다 (캐시 일관성 확인용)
    [[nodiscard]] u64 mountRevision() const noexcept { return m_revision.load(std::memory_order_acquire); }

private:
    struct Mount {
        MountId id;
        VirtualPath point;
        MountOptions options;
        std::shared_ptr<IFileProvider> provider;
        u64 order = 0;
    };
    struct Candidate {
        std::shared_ptr<IFileProvider> provider;
        std::string relative;
        MountId id;
        bool readOnly = false;
    };
    [[nodiscard]] axiontela::SmallVector<Candidate, 8> candidates(const VirtualPath& path) const;
    Result<void> listInto(const VirtualPath& dir, bool recursive, u32 depth, std::vector<DirListing>& out) const;

    SecurityLimits m_limits;
    mutable std::shared_mutex m_mutex;
    std::vector<Mount> m_mounts; // 정렬 상태 유지 (위 규칙 순서)
    std::vector<std::pair<std::string, VirtualPath>> m_aliases;
    u64 m_nextId = 1;
    std::atomic<u64> m_revision{0};
};

} // namespace thesoryta
