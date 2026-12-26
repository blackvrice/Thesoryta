#pragma once
// 영구 에셋 색인 · 폴더 훑기 (Registry). docs/ARCHITECTURE.md 6.3, 바이트 규칙 docs/ASSET-FORMAT.md 4장.
//
// 색인 파일 (.tindex): 레지스트리의 스냅숏. 지우면 훑기로 다시 만든다 (캐시와 같은 지위 — 진실원은 원본 + 사이드카).
//   saveIndex(path, metas)  원자적으로 쓴다 (임시 파일 → 이름 바꾸기) — 쓰다 죽어도 옛 색인이 남는다
//   loadIndex(path)         SHA-256 확인 · 형식 버전 · 한계 검사. 손상 = ValidationFailed → 호출자가 다시 훑는다
//
// 훑기 (scanDirectory): OS 폴더를 읽기만 한다 (원본 · 사이드카를 바꾸지 않는다). 사이드카 (<원본>.tmeta) 의 id 가 안정
// id 다. 사이드카가 없으면 경로 id (AssetId::fromPath) 를 쓰고 unidentified 로 알린다 — assignSidecarIds 가 무작위 id 의
// 사이드카를 써서 "가져오기" 를 마친다 (Sandbox AssetDatabase 의 importAssets 와 같은 규칙). 문제 코드:
//   S1 사이드카 깨짐 (경고 — 경로 id)   S2 사이드카 없음 (경고 — 경로 id)   S3 같은 id 다른 내용 (오류 — 둘 다 뺀다)
//   S4 짝 없는 사이드카 (경고)           S5 경로 · 크기 · 링크 (경고 — 건너뜀)  S6 같은 id 같은 내용 (정보 — 사본)
//
// 스레드 안전: 함수만. 같은 폴더를 동시에 훑어도 된다 (읽기만).

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <thesoryta/registry/Metadata.hpp>

namespace axiontela::inline AXIONTELA_ABI_NAMESPACE {
class JobSystem;
}

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

inline constexpr std::string_view kSidecarSuffix = ".tmeta";
inline constexpr u32 kIndexSchemaVersion = 1;

[[nodiscard]] Result<void> saveIndex(const std::filesystem::path& file, std::span<const AssetMetadata> assets);
[[nodiscard]] Result<std::vector<AssetMetadata>> loadIndex(const std::filesystem::path& file,
                                                           const SecurityLimits& limits = defaultLimits());

enum class ScanSeverity : u8 { Info, Warning, Error };

struct ScanIssue {
    ScanSeverity severity = ScanSeverity::Warning;
    std::string code; // "S1" … "S6"
    std::string path; // 루트 기준 상대 경로 ('/')
    std::string message;
};

// 다른 사이드카 형식 (예: Sandbox/Genesyra 의 <원본>.meta JSON) 을 읽는 훅. 원본 파일 경로를 받아 사이드카가 없으면
// nullopt, 있으면 그 메타데이터 (id · type · 태그 …), 깨졌으면 오류.
using SidecarReader = std::function<Result<std::optional<AssetMetadata>>(const std::filesystem::path& source)>;

struct ScanOptions {
    std::string virtualRoot = "assets://"; // 루트 폴더가 이 가상 경로가 된다
    bool computeHashes = true;
    std::vector<std::string> ignoreNames = {".git", ".svn", ".thesoryta", ".DS_Store", "Thumbs.db"};
    std::vector<std::string> extraSidecarSuffixes{}; // 원본이 아닌 사이드카로 볼 확장자 (".meta" — 외부 형식)
    SidecarReader externalSidecar{};                 // tmeta 가 없을 때 읽는다
    // 크기 · 수정 시각이 같으면 이전 색인의 해시를 다시 쓴다 (빠른 증분 훑기). 기본 끔 — 켜면 같은 크기 · 같은 시각의
    // 수정은 놓친다 (시각만으로 유효성을 판단하는 것이므로 캐시 · 빌드에서는 쓰지 않는다)
    const std::vector<AssetMetadata>* previous = nullptr;
    bool reuseHashIfUnchanged = false;
    axiontela::JobSystem* jobs = nullptr; // 있으면 해시를 병렬로
    SecurityLimits limits{};
};

struct ScanResult {
    std::vector<AssetMetadata> assets;     // 가상 경로 순
    std::vector<std::string> unidentified; // 사이드카가 없거나 깨진 원본 (상대 경로)
    std::vector<ScanIssue> issues;
    usize filesVisited = 0;
    u64 bytesHashed = 0;

    [[nodiscard]] bool ok() const noexcept; // 오류 0
};

[[nodiscard]] Result<ScanResult> scanDirectory(const std::filesystem::path& root, const ScanOptions& options = {});

// unidentified 원본마다 새 id 의 사이드카를 쓴다 (원자적). 쓴 개수. 오류 (S3) 가 있는 결과면 쓰지 않는다.
// newId 가 없으면 AssetId::generate. scan 의 assets 에서 그 원본의 id 도 새 id 로 바꾼다
[[nodiscard]] Result<usize> assignSidecarIds(const std::filesystem::path& root, ScanResult& scan,
                                             const std::function<AssetId()>& newId = {});

} // namespace thesoryta
