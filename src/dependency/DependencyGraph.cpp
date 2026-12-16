#include <thesoryta/dependency/DependencyGraph.hpp>

#include <algorithm>
#include <deque>
#include <mutex>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {
int strength(DependencyKind k) noexcept {
    switch (k) {
    case DependencyKind::Required:
        return 2;
    case DependencyKind::Optional:
        return 1;
    case DependencyKind::Soft:
        return 0;
    }
    return 0;
}
} // namespace

void DependencyGraph::invalidateIncrementalLocked(AssetId changedId) {
    // changedId 및 changedId 가 도달 가능한 하위 의존 노드들의 역의존 캐시만 증분 무효화한다
    std::unordered_set<AssetId> affected{changedId};
    std::deque<AssetId> q{changedId};
    while (!q.empty()) {
        const AssetId cur = q.front();
        q.pop_front();
        if (const auto it = m_out.find(cur); it != m_out.end()) {
            for (const auto& d : it->second) {
                if (affected.insert(d.id).second) {
                    q.push_back(d.id);
                }
            }
        }
    }
    std::lock_guard clock(m_cacheMutex);
    for (const AssetId& n : affected) {
        m_revCacheNoSoft.erase(n);
        m_revCacheWithSoft.erase(n);
    }
}

void DependencyGraph::setDependencies(AssetId id, std::span<const AssetDependency> deps) {
    std::vector<AssetDependency> merged;
    merged.reserve(deps.size());
    for (const auto& d : deps) {
        if (d.id == id || !d.id.valid()) {
            continue;
        }
        auto it = std::find_if(merged.begin(), merged.end(), [&](const AssetDependency& m) { return m.id == d.id; });
        if (it == merged.end()) {
            merged.push_back(d);
        } else if (strength(d.kind) > strength(it->kind)) {
            it->kind = d.kind;
            if (!d.expectedHash.isZero()) {
                it->expectedHash = d.expectedHash;
            }
        }
    }
    std::sort(merged.begin(), merged.end(), [](const AssetDependency& a, const AssetDependency& b) { return a.id < b.id; });

    std::unique_lock lock(m_mutex);
    // 기존 하위 의존 노드의 역의존 캐시 무효화
    invalidateIncrementalLocked(id);
    if (auto old = m_out.find(id); old != m_out.end()) {
        for (const auto& d : old->second) {
            auto& in = m_in[d.id];
            std::erase_if(in, [&](const auto& p) { return p.first == id; });
            if (in.empty()) {
                m_in.erase(d.id);
            }
        }
    }
    for (const auto& d : merged) {
        m_in[d.id].emplace_back(id, d.kind);
    }
    m_out[id] = std::move(merged);
    // 새 하위 의존 노드의 역의존 캐시 무효화
    invalidateIncrementalLocked(id);
    ++m_revision;
}

void DependencyGraph::removeAsset(AssetId id) {
    std::unique_lock lock(m_mutex);
    const auto old = m_out.find(id);
    if (old == m_out.end()) {
        return;
    }
    invalidateIncrementalLocked(id);
    for (const auto& d : old->second) {
        auto& in = m_in[d.id];
        std::erase_if(in, [&](const auto& p) { return p.first == id; });
        if (in.empty()) {
            m_in.erase(d.id);
        }
    }
    m_out.erase(old);
    ++m_revision;
}

void DependencyGraph::clear() {
    std::unique_lock lock(m_mutex);
    m_out.clear();
    m_in.clear();
    {
        std::lock_guard clock(m_cacheMutex);
        m_revCacheNoSoft.clear();
        m_revCacheWithSoft.clear();
    }
    ++m_revision;
}

bool DependencyGraph::contains(AssetId id) const {
    std::shared_lock lock(m_mutex);
    return m_out.contains(id);
}

std::vector<AssetDependency> DependencyGraph::direct(AssetId id) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_out.find(id);
    return it == m_out.end() ? std::vector<AssetDependency>{} : it->second;
}

std::vector<AssetId> DependencyGraph::dependents(AssetId id, bool includeSoft) const {
    std::shared_lock lock(m_mutex);
    std::vector<AssetId> out;
    if (const auto it = m_in.find(id); it != m_in.end()) {
        for (const auto& [from, kind] : it->second) {
            if (includeSoft || kind != DependencyKind::Soft) {
                out.push_back(from);
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

Result<std::vector<AssetId>> DependencyGraph::transitive(AssetId id, const TraversalOptions& o) const {
    std::shared_lock lock(m_mutex);
    std::vector<AssetId> out;
    std::unordered_set<AssetId> seen{id};
    std::deque<std::pair<AssetId, u32>> queue{{id, 0}};
    while (!queue.empty()) {
        const auto [cur, depth] = queue.front();
        queue.pop_front();
        const auto it = m_out.find(cur);
        if (it == m_out.end()) {
            continue;
        }
        for (const auto& d : it->second) {
            if (!follow(d.kind, o) || !seen.insert(d.id).second) {
                continue;
            }
            if (depth + 1 > o.maxDepth) {
                return makeError(ErrorCode::OutOfRange, "dependency chain is deeper than maxDepth", id.toString());
            }
            out.push_back(d.id);
            queue.emplace_back(d.id, depth + 1);
        }
    }
    return out;
}

std::vector<AssetId> DependencyGraph::transitiveDependents(AssetId id, bool includeSoft) const {
    std::shared_lock lock(m_mutex);
    {
        std::lock_guard clock(m_cacheMutex);
        auto& cache = includeSoft ? m_revCacheWithSoft : m_revCacheNoSoft;
        if (const auto it = cache.find(id); it != cache.end()) {
            return it->second;
        }
    }
    std::vector<AssetId> out;
    std::unordered_set<AssetId> seen{id};
    std::deque<AssetId> queue{id};
    while (!queue.empty()) {
        const AssetId cur = queue.front();
        queue.pop_front();
        const auto it = m_in.find(cur);
        if (it == m_in.end()) {
            continue;
        }
        for (const auto& [from, kind] : it->second) {
            if ((includeSoft || kind != DependencyKind::Soft) && seen.insert(from).second) {
                out.push_back(from);
                queue.push_back(from);
            }
        }
    }
    std::sort(out.begin(), out.end());
    {
        std::lock_guard clock(m_cacheMutex);
        auto& cache = includeSoft ? m_revCacheWithSoft : m_revCacheNoSoft;
        cache.emplace(id, out);
    }
    return out;
}

std::vector<AssetId> DependencyGraph::affectedAssets(std::span<const AssetId> changed, bool includeSoft) const {
    std::unordered_set<AssetId> affected;
    for (const AssetId& id : changed) {
        for (const AssetId& dep : transitiveDependents(id, includeSoft)) {
            affected.insert(dep);
        }
    }
    std::vector<AssetId> out(affected.begin(), affected.end());
    std::sort(out.begin(), out.end());
    return out;
}

Result<std::vector<AssetId>> DependencyGraph::loadOrder(std::span<const AssetId> roots, const TraversalOptions& o) const {
    std::shared_lock lock(m_mutex);
    // 반복 DFS 후위 순서. 색: 0 = 처음, 1 = 스택 위 (회색), 2 = 끝 (검정)
    std::unordered_map<AssetId, u8> color;
    std::vector<AssetId> order;
    std::vector<AssetId> sortedRoots(roots.begin(), roots.end());
    std::sort(sortedRoots.begin(), sortedRoots.end());
    sortedRoots.erase(std::unique(sortedRoots.begin(), sortedRoots.end()), sortedRoots.end());
    struct Frame {
        AssetId id;
        usize next = 0;
    };
    static const std::vector<AssetDependency> kNone;
    for (const AssetId& root : sortedRoots) {
        if (color[root] == 2) {
            continue;
        }
        std::vector<Frame> stack{{root, 0}};
        color[root] = 1;
        while (!stack.empty()) {
            Frame& f = stack.back();
            const auto it = m_out.find(f.id);
            const auto& deps = it == m_out.end() ? kNone : it->second;
            bool pushed = false;
            while (f.next < deps.size()) {
                const AssetDependency& d = deps[f.next++];
                if (!follow(d.kind, o) || d.kind == DependencyKind::Soft) {
                    continue; // Soft 는 순서에 들지 않는다
                }
                u8& c = color[d.id];
                if (c == 1) {
                    std::string path;
                    bool in = false;
                    for (const auto& fr : stack) {
                        in = in || fr.id == d.id;
                        if (in) {
                            path += fr.id.toString() + " -> ";
                        }
                    }
                    path += d.id.toString();
                    return makeError(ErrorCode::ValidationFailed, "circular dependency: " + path);
                }
                if (c == 0) {
                    if (stack.size() >= o.maxDepth) {
                        return makeError(ErrorCode::OutOfRange, "dependency chain is deeper than maxDepth",
                                         root.toString());
                    }
                    c = 1;
                    stack.push_back({d.id, 0});
                    pushed = true;
                    break;
                }
            }
            if (!pushed) {
                color[stack.back().id] = 2;
                order.push_back(stack.back().id);
                stack.pop_back();
            }
        }
    }
    return order;
}

std::vector<std::vector<AssetId>> DependencyGraph::findCycles(bool includeOptional) const {
    std::shared_lock lock(m_mutex);
    TraversalOptions o;
    o.includeOptional = includeOptional;
    o.includeSoft = false;
    // 반복 Tarjan
    std::unordered_map<AssetId, u32> index;
    std::unordered_map<AssetId, u32> low;
    std::unordered_set<AssetId> onStack;
    std::vector<AssetId> stack;
    std::vector<std::vector<AssetId>> out;
    u32 counter = 0;
    std::vector<AssetId> nodes;
    nodes.reserve(m_out.size());
    for (const auto& [id, deps] : m_out) {
        nodes.push_back(id);
    }
    std::sort(nodes.begin(), nodes.end());
    static const std::vector<AssetDependency> kNone;
    struct Frame {
        AssetId id;
        usize next = 0;
    };
    for (const AssetId& start : nodes) {
        if (index.contains(start)) {
            continue;
        }
        std::vector<Frame> call{{start, 0}};
        index[start] = low[start] = counter++;
        stack.push_back(start);
        onStack.insert(start);
        while (!call.empty()) {
            Frame& f = call.back();
            const auto it = m_out.find(f.id);
            const auto& deps = it == m_out.end() ? kNone : it->second;
            bool pushed = false;
            while (f.next < deps.size()) {
                const AssetDependency& d = deps[f.next++];
                if (!follow(d.kind, o)) {
                    continue;
                }
                if (!index.contains(d.id)) {
                    index[d.id] = low[d.id] = counter++;
                    stack.push_back(d.id);
                    onStack.insert(d.id);
                    call.push_back({d.id, 0});
                    pushed = true;
                    break;
                }
                if (onStack.contains(d.id)) {
                    low[f.id] = std::min(low[f.id], index[d.id]);
                }
            }
            if (pushed) {
                continue;
            }
            const AssetId v = f.id;
            call.pop_back();
            if (!call.empty()) {
                low[call.back().id] = std::min(low[call.back().id], low[v]);
            }
            if (low[v] == index[v]) {
                std::vector<AssetId> scc;
                for (;;) {
                    const AssetId w = stack.back();
                    stack.pop_back();
                    onStack.erase(w);
                    scc.push_back(w);
                    if (w == v) {
                        break;
                    }
                }
                if (scc.size() > 1) {
                    std::sort(scc.begin(), scc.end());
                    out.push_back(std::move(scc));
                }
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<MissingDependency> DependencyGraph::findMissing(const std::function<bool(AssetId)>& exists) const {
    std::vector<MissingDependency> out;
    std::shared_lock lock(m_mutex);
    for (const auto& [from, deps] : m_out) {
        for (const auto& d : deps) {
            if (d.kind == DependencyKind::Required && !exists(d.id)) {
                out.push_back({from, d});
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const MissingDependency& a, const MissingDependency& b) {
        return a.from != b.from ? a.from < b.from : a.dependency.id < b.dependency.id;
    });
    return out;
}

std::vector<VersionMismatch> DependencyGraph::findVersionMismatches(
    const std::function<std::optional<ContentHash>(AssetId)>& currentHash) const {
    std::vector<VersionMismatch> out;
    std::shared_lock lock(m_mutex);
    for (const auto& [from, deps] : m_out) {
        for (const auto& d : deps) {
            if (d.expectedHash.isZero()) {
                continue;
            }
            const auto now = currentHash(d.id);
            if (now && *now != d.expectedHash) {
                out.push_back({from, d.id, d.expectedHash, *now});
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const VersionMismatch& a, const VersionMismatch& b) {
        return a.from != b.from ? a.from < b.from : a.to < b.to;
    });
    return out;
}

usize DependencyGraph::nodeCount() const {
    std::shared_lock lock(m_mutex);
    std::unordered_set<AssetId> all;
    for (const auto& [id, deps] : m_out) {
        all.insert(id);
        for (const auto& d : deps) {
            all.insert(d.id);
        }
    }
    return all.size();
}

usize DependencyGraph::edgeCount() const {
    std::shared_lock lock(m_mutex);
    usize n = 0;
    for (const auto& [id, deps] : m_out) {
        n += deps.size();
    }
    return n;
}

bool DependencyGraph::hasCycle(bool includeOptional) const {
    return !findCycles(includeOptional).empty();
}

u64 DependencyGraph::revision() const {
    std::shared_lock lock(m_mutex);
    return m_revision;
}

} // namespace thesoryta
