#pragma once
// .tpack 패키지 — 쓰기 · 읽기 · 검증 · 비교 (Package). 바이트 규칙: docs/PACKAGE-FORMAT.md.
//
// 파일 = 고정 머리 (128 바이트) · 데이터 (청크를 이어 붙임) · 목차 (TOC, 파일 끝). 정수는 모두 리틀 엔디언.
// 에셋 하나 = 청크 목록 (청크 = 원래 크기 chunkSize 이하 조각, 청크마다 따로 압축 · SHA-256). 그래서
//   - 실행 중 패키지 전체를 메모리에 올리지 않는다: 열기 = 머리 + 목차만, 읽기 = 필요한 청크만
//   - 부분 읽기 (readRange) 는 그 범위의 청크만 읽고 확인한다
//   - 같은 내용의 에셋 · 같은 청크는 한 번만 저장한다 (중복 제거)
//   - 패치 크기 = 새 패키지에서 옛 패키지에 없는 청크의 합 (diffPackages)
//
//   PackageBuilder b;
//   b.addDirectory("./project/assets");
//   auto built = b.build({.output = "game.tpack", .name = "base", .version = "1.0.0"});
//
//   auto pack = PackageReader::open("game.tpack");
//   auto bytes = (*pack)->read("textures/player.png");
//
// 무결성: 목차 SHA-256 (머리에) · 청크 SHA-256 · 에셋 내용 SHA-256. 이것은 무결성 (손상 · 변조 감지) 이지 배포자 인증이
// 아니다 — 디지털 서명은 형식에 자리만 있고 (flags bit 0) v1 은 쓰지 않는다 (docs/SECURITY.md).
//
// 스레드 안전: PackageReader 는 열린 뒤 읽기 전용 — 모든 읽기를 여러 스레드에서 동시에 해도 된다.
// PackageBuilder 는 한 스레드에서 쓴다 (build 안의 압축 · 해시는 jobs 가 있으면 병렬).

#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include <axiontela/task/TaskScheduler.hpp>

#include <thesoryta/core/ContentHash.hpp>
#include <thesoryta/core/Ids.hpp>
#include <thesoryta/core/Limits.hpp>
#include <thesoryta/package/Compression.hpp>
#include <thesoryta/registry/Metadata.hpp>
#include <thesoryta/vfs/RandomAccessFile.hpp>

namespace axiontela::inline AXIONTELA_ABI_NAMESPACE {
class JobSystem;
}

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

inline constexpr std::string_view kPackageExtension = ".tpack";
inline constexpr u16 kPackageFormatMajor = 1;
inline constexpr u16 kPackageFormatMinor = 0;
inline constexpr u32 kPackageHeaderBytes = 128;
inline constexpr u32 kDefaultChunkBytes = 256u * 1024;

enum class PackageKind : u32 { Base = 0, Patch = 1, Dlc = 2 };
[[nodiscard]] std::string_view packageKindName(PackageKind k) noexcept;

struct PackageDependency {
    PackageId id;
    std::string name;
    std::string version; // 필요한 버전 (정확히 — 범위는 [계획])
    friend bool operator==(const PackageDependency&, const PackageDependency&) = default;
};

struct PackageChunk {
    u64 offset = 0;     // 데이터 영역 시작에서
    u32 storedBytes = 0;
    u32 rawBytes = 0;
    u8 codec = codec_ids::kNone;
    ContentHash storedHash; // 저장된 (압축된) 바이트의 SHA-256
};

struct PackageEntry {
    AssetId id;
    std::string path;     // 패키지 안 상대 경로 (정규화 — 마운트 지점 아래 경로)
    std::string typeName;
    u64 size = 0;         // 원래 크기
    ContentHash contentHash;
    std::vector<u32> chunks; // 청크 표 색인 (순서대로 이으면 원래 바이트)
    std::vector<u8> metadata; // encodeMetadata 결과 (없으면 빈)
    bool removed = false;     // 패치 패키지의 삭제 표시 (데이터 없음)
};

struct PackageInfo {
    PackageId id;
    std::string name;
    std::string version;
    PackageKind kind = PackageKind::Base;
    u32 chunkBytes = kDefaultChunkBytes;
    u16 formatMajor = kPackageFormatMajor;
    u16 formatMinor = kPackageFormatMinor;
    std::vector<PackageDependency> dependencies;
    u64 fileBytes = 0;
    u64 dataBytes = 0;
    u64 tocBytes = 0;
    ContentHash tocHash;
};

// --- 읽기 -------------------------------------------------------------------

struct PackageVerifyReport {
    u64 entriesChecked = 0;
    u64 chunksChecked = 0;
    u64 bytesChecked = 0;
    std::vector<std::string> problems; // 비면 통과

    [[nodiscard]] bool ok() const noexcept { return problems.empty(); }
};

class PackageReader {
public:
    struct Options {
        SecurityLimits limits{};
        std::shared_ptr<const CompressionRegistry> codecs{}; // 없으면 기본 (None 만)
        // 부분 읽기 (readRange · VFS 흘려 읽기) 가 확인한 청크를 이만큼 기억한다 — 같은 청크의 작은 읽기를 다시
        // 풀고 해시하지 않는다. 0 = 끔
        u64 chunkCacheBytes = u64{4} << 20;
    };

    // 머리 · 목차를 읽고 모든 오프셋 · 크기 · 색인을 검증한다. 데이터는 읽지 않는다
    [[nodiscard]] static Result<std::shared_ptr<PackageReader>> open(const std::filesystem::path& file, Options options);
    [[nodiscard]] static Result<std::shared_ptr<PackageReader>> open(const std::filesystem::path& file);

    [[nodiscard]] const PackageInfo& info() const noexcept { return m_info; }
    [[nodiscard]] std::span<const PackageEntry> entries() const noexcept { return m_entries; }
    [[nodiscard]] std::span<const PackageChunk> chunks() const noexcept { return m_chunks; }
    [[nodiscard]] const PackageEntry* find(std::string_view path) const;
    [[nodiscard]] const PackageEntry* find(AssetId id) const;
    // 목록 (path 의 한 단계 아래 — 파일 · 디렉터리)
    [[nodiscard]] bool isDirectory(std::string_view path) const;
    [[nodiscard]] std::vector<std::pair<std::string, const PackageEntry*>> listDirectory(std::string_view path) const;
    // 패치 패키지의 path 바로 아래에 삭제 표시(removed)된 직계 항목 이름 목록
    [[nodiscard]] std::vector<std::string> listRemovedInDirectory(std::string_view path) const;

    // 에셋 전체. 모든 청크의 SHA-256 을 확인한다. 압축 청크가 있는 에셋은 풀어낸 결과의 내용 SHA-256 도 확인한다
    // (무압축 청크만이면 청크 해시가 이미 모든 바이트를 덮으므로 생략 — verify 는 항상 확인)
    [[nodiscard]] Result<std::vector<u8>> read(const PackageEntry& entry) const;
    [[nodiscard]] Result<std::vector<u8>> read(std::string_view path) const;
    // 여러 청크로 이루어진 대용량 에셋을 jobs 로 병렬 읽기 · SHA-256 검증 · 압축 해제한다
    [[nodiscard]] Result<std::vector<u8>> readParallel(const PackageEntry& entry, axiontela::JobSystem* jobs) const;
    // 부분 읽기 — 필요한 청크만 (청크 SHA-256 확인). 범위가 밖이면 OutOfRange
    [[nodiscard]] Result<usize> readRange(const PackageEntry& entry, u64 offset, std::span<u8> dst) const;
    // 메타데이터 (없으면 nullopt)
    [[nodiscard]] Result<std::optional<AssetMetadata>> metadata(const PackageEntry& entry) const;

    // 모든 청크 · 에셋을 확인한다 (jobs 가 있으면 병렬)
    [[nodiscard]] PackageVerifyReport verify(axiontela::JobSystem* jobs = nullptr) const;
    // dir 아래에 풀어 쓴다 (원자적 · 경로 안전). 쓴 파일 수
    [[nodiscard]] Result<usize> extractAll(const std::filesystem::path& dir) const;

    PackageReader(RandomAccessFile file, Options options) : m_file(std::move(file)), m_options(std::move(options)) {}

private:
    Result<void> parse();
    [[nodiscard]] Result<void> readChunk(u32 index, std::span<u8> raw) const;
    [[nodiscard]] Result<std::shared_ptr<const std::vector<u8>>> cachedChunk(u32 index) const;
    [[nodiscard]] Result<std::vector<u8>> readEntry(const PackageEntry& entry, bool checkContent) const;

    RandomAccessFile m_file;
    Options m_options;
    PackageInfo m_info;
    u64 m_dataOffset = 0;
    std::vector<PackageChunk> m_chunks;
    std::vector<PackageEntry> m_entries; // path 순
    std::unordered_map<std::string_view, usize> m_byPath;
    std::unordered_map<AssetId, usize> m_byId;

    mutable std::mutex m_cacheMutex;
    mutable std::pmr::unsynchronized_pool_resource m_cachePool;
    mutable std::pmr::list<std::pair<u32, std::shared_ptr<const std::vector<u8>>>> m_cacheLru{&m_cachePool}; // 앞 = 최근
    mutable std::unordered_map<u32, decltype(m_cacheLru)::iterator> m_cacheIndex;
    mutable u64 m_cacheBytes = 0;
};

// --- 쓰기 -------------------------------------------------------------------

struct PackageBuildOptions {
    std::filesystem::path output;
    std::string name = "package";
    std::string version = "0.0.0";
    PackageKind kind = PackageKind::Base;
    std::optional<PackageId> id{}; // 없으면 PackageId::fromName(name)
    std::vector<PackageDependency> dependencies{};
    // 메타데이터가 없는 에셋의 id = AssetId::fromPath(virtualRoot + 경로) — scanDirectory 가 같은 루트에서 주는 id 와 같다
    std::string virtualRoot = "assets://";
    u32 chunkBytes = kDefaultChunkBytes;
    u8 codec = codec_ids::kNone;
    int level = 0;
    // 압축해도 이 비율보다 작아지지 않으면 그 청크는 무압축으로 둔다 (이미 압축된 데이터를 다시 압축해 느려지는 일 방지)
    double minSavingsRatio = 0.03;
    std::shared_ptr<const CompressionRegistry> codecs{}; // 없으면 기본
    axiontela::JobSystem* jobs = nullptr;
    SecurityLimits limits{};
    // 병렬 빌드 메모리 예산 (배치당 원시/압축 버퍼 상한 — 기본 64 MiB)
    u64 memoryBudgetBytes = u64{64} << 20;
    // 진행률 콜백 (호출 스레드에서 각 에셋 커밋 시 불린다)
    std::function<void(u64 doneEntries, u64 totalEntries, u64 doneBytes, u64 totalBytes)> onProgress{};
    // 취소 토큰 (취소 시 ErrorCode::Cancelled 반환, 임시 파일 삭제, 기존 출력 파일 보존)
    axiontela::CancellationToken cancelToken{};
};

struct PackageBuildResult {
    std::filesystem::path file;
    PackageInfo info;
    u64 entries = 0;
    u64 rawBytes = 0;          // 에셋 원래 크기 합
    u64 storedBytes = 0;       // 데이터 영역 크기
    u64 dedupedEntries = 0;    // 다른 에셋과 내용이 같아 데이터를 공유한 에셋
    u64 dedupedChunks = 0;     // 다른 청크와 같아 공유한 청크
    u64 compressedChunks = 0;
    u64 storedRawChunks = 0;   // 압축 이득이 없어 무압축으로 둔 청크 (codec != None 일 때)
};

struct PackageAddOptions {
    std::optional<AssetMetadata> metadata{}; // 없으면 id = AssetId::fromPath(virtualRoot + path), 메타데이터는 저장하지 않는다
    bool compress = true;                  // false = 이 에셋은 압축하지 않는다 (이미 압축된 형식)
};

class PackageBuilder {
public:
    PackageBuilder() = default;

    // 메모리 바이트
    Result<void> addBytes(std::string_view path, std::vector<u8> bytes, PackageAddOptions options = {});
    // OS 파일 (build 때 흘려 읽는다 — 큰 파일도 메모리에 다 올리지 않는다)
    Result<void> addFile(std::string_view path, const std::filesystem::path& source, PackageAddOptions options = {});
    // 폴더 전체 (사이드카 .tmeta 는 파일로 넣지 않고 그 원본의 메타데이터로 읽는다). 넣은 수
    Result<usize> addDirectory(const std::filesystem::path& dir, std::string_view prefix = {});
    // 패치: 지운 에셋 표시
    Result<void> addRemoval(std::string_view path, AssetId id);

    [[nodiscard]] usize size() const noexcept { return m_items.size(); }
    // 결정적: 같은 입력 · 옵션 = 같은 바이트 (시각을 넣지 않는다, 경로 순)
    [[nodiscard]] Result<PackageBuildResult> build(const PackageBuildOptions& options) const;

private:
    struct Item {
        std::string path;
        std::variant<std::monostate, std::vector<u8>, std::filesystem::path> source;
        PackageAddOptions options;
        bool removed = false;
        AssetId removedId;
    };
    std::vector<Item> m_items;
};

// --- 비교 (패치 계획) ---------------------------------------------------------

struct PackageDiff {
    std::vector<std::string> added;
    std::vector<std::string> removed;
    std::vector<std::string> changed;
    std::vector<std::string> unchanged;
    u64 newChunkBytes = 0;    // next 에만 있는 청크 (저장 크기) — 받아야 할 데이터
    u64 reusedChunkBytes = 0; // base 에도 있는 청크
};

[[nodiscard]] PackageDiff diffPackages(const PackageReader& base, const PackageReader& next);

} // namespace thesoryta
