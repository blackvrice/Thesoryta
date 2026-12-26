#pragma once
// 에셋 의존 그래프 (Dependency). docs/ARCHITECTURE.md 7장.
//
//   DependencyGraph g;
//   g.setDependencies(prefab, prefabMeta.dependencies);   // 나가는 간선을 통째로 바꾼다
//   auto order = g.loadOrder(std::span(&prefab, 1));       // 의존이 먼저 (위상 순서), 순환이면 오류
//   auto affected = g.transitiveDependents(texture);       // 텍스처가 바뀌면 다시 빌드 · 로딩할 것
//
// 간선 종류 (DependencyKind):
//   Required  로딩 순서 · 순환 검사 · 누락 검사에 든다
//   Optional  로딩 순서 · 순환 검사에 든다 (없어도 오류가 아니다)
//   Soft      논리 참조만 — 순서 · 순환에서 빠진다 (상호 참조는 Soft 로 끊는다). 역참조 · 영향 분석에는 든다
//
// 알고리즘은 모두 반복 (재귀 없음) — 깊은 사슬 (악성 콘텐츠) 에서도 스택이 넘치지 않는다. 깊이 한계는 maxDepth.
// 스레드 안전: 모든 메서드를 동시에 불러도 된다 (읽기-쓰기 잠금).

#include <functional>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <thesoryta/registry/Metadata.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

struct TraversalOptions {
    bool includeOptional = true;
    bool includeSoft = false;
    u32 maxDepth = 256;
};

struct MissingDependency {
    AssetId from;
    AssetDependency dependency;
};

struct VersionMismatch {
    AssetId from;
    AssetId to;
    ContentHash expected;
    ContentHash actual;
};

class DependencyGraph {
public:
    DependencyGraph() = default;
    DependencyGraph(const DependencyGraph&) = delete;
    DependencyGraph& operator=(const DependencyGraph&) = delete;

    // id 의 나가는 간선을 바꾼다 (같은 대상이 두 번이면 더 강한 종류 하나: Required > Optional > Soft)
    void setDependencies(AssetId id, std::span<const AssetDependency> deps);
    // 노드와 나가는 간선을 지운다. 들어오는 간선은 남는다 (그 에셋들의 누락 의존이 된다)
    void removeAsset(AssetId id);
    void clear();

    [[nodiscard]] bool contains(AssetId id) const; // 나가는 간선을 등록한 적이 있는가
    [[nodiscard]] std::vector<AssetDependency> direct(AssetId id) const;
    [[nodiscard]] std::vector<AssetId> dependents(AssetId id, bool includeSoft = true) const;
    // 전이 의존 (BFS 순, 자기 자신 제외). 깊이를 넘으면 OutOfRange
    [[nodiscard]] Result<std::vector<AssetId>> transitive(AssetId id, const TraversalOptions& options = {}) const;
    // 전이 역의존 — 이것이 바뀌면 영향을 받는 것 (Soft 포함 여부는 옵션)
    [[nodiscard]] std::vector<AssetId> transitiveDependents(AssetId id, bool includeSoft = false) const;
    // 변경된 여러 에셋이 영향을 주는 모든 역의존 에셋 (결정적 순서, 중복 제거)
    [[nodiscard]] std::vector<AssetId> affectedAssets(std::span<const AssetId> changed, bool includeSoft = false) const;
    // roots 와 그 전이 의존의 로딩 순서 (의존이 먼저, 결정적 — 같은 그래프는 같은 순서). 순환이면 ValidationFailed
    // (메시지에 순환 경로)
    [[nodiscard]] Result<std::vector<AssetId>> loadOrder(std::span<const AssetId> roots,
                                                         const TraversalOptions& options = {}) const;
    // 순환 (Tarjan SCC — 크기 2 이상). Soft 제외
    [[nodiscard]] std::vector<std::vector<AssetId>> findCycles(bool includeOptional = true) const;
    [[nodiscard]] bool hasCycle(bool includeOptional = true) const;
    // Required 의존 중 exists 가 거짓인 것
    [[nodiscard]] std::vector<MissingDependency> findMissing(const std::function<bool(AssetId)>& exists) const;
    // expectedHash 가 있는 간선 중 지금 해시와 다른 것
    [[nodiscard]] std::vector<VersionMismatch> findVersionMismatches(
        const std::function<std::optional<ContentHash>(AssetId)>& currentHash) const;

    [[nodiscard]] usize nodeCount() const;
    [[nodiscard]] usize edgeCount() const;
    // 그래프 변경마다 증가하는 버전 번호
    [[nodiscard]] u64 revision() const;

private:
    [[nodiscard]] bool follow(DependencyKind kind, const TraversalOptions& o) const noexcept {
        return kind == DependencyKind::Required || (kind == DependencyKind::Optional && o.includeOptional) ||
               (kind == DependencyKind::Soft && o.includeSoft);
    }
    void invalidateIncrementalLocked(AssetId changedId);

    mutable std::shared_mutex m_mutex;
    std::unordered_map<AssetId, std::vector<AssetDependency>> m_out;
    std::unordered_map<AssetId, std::vector<std::pair<AssetId, DependencyKind>>> m_in;
    u64 m_revision = 0;

    // 증분 무효화되는 역의존 캐시 (mutable mutex 로 읽기 잠금 중에도 안전하게 갱신)
    mutable std::mutex m_cacheMutex;
    mutable std::unordered_map<AssetId, std::vector<AssetId>> m_revCacheNoSoft;
    mutable std::unordered_map<AssetId, std::vector<AssetId>> m_revCacheWithSoft;
};

} // namespace thesoryta
