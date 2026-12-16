#include <thesoryta/registry/AssetRegistry.hpp>

#include <algorithm>

#include <thesoryta/vfs/VirtualPath.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

template <class C, class V>
void eraseValue(C& c, const V& v) {
    c.erase(std::remove(c.begin(), c.end(), v), c.end());
}

bool pathHasPrefix(std::string_view path, std::string_view prefix) noexcept {
    if (prefix.empty()) {
        return true;
    }
    if (!path.starts_with(prefix)) {
        return false;
    }
    return path.size() == prefix.size() || prefix.ends_with('/') || path[prefix.size()] == '/';
}

} // namespace

std::string_view assetStatusName(AssetStatus s) noexcept {
    switch (s) {
    case AssetStatus::Available:
        return "available";
    case AssetStatus::Missing:
        return "missing";
    case AssetStatus::Invalid:
        return "invalid";
    }
    return "unknown";
}

Result<void> AssetRegistry::prepare(AssetMetadata& meta) const {
    meta.normalize();
    if (!meta.virtualPath.empty()) {
        auto p = VirtualPath::parse(meta.virtualPath, m_limits);
        if (!p) {
            Error e = p.error();
            e.context = meta.virtualPath;
            return std::unexpected(std::move(e));
        }
        meta.virtualPath = p->toString();
    }
    return validateMetadata(meta, m_limits);
}

Result<void> AssetRegistry::checkAddLocked(const AssetMetadata& meta,
                                           const std::unordered_set<std::string>* pendingPaths) const {
    if (m_byId.contains(meta.id)) {
        return makeError(ErrorCode::AlreadyExists, "asset id is already registered", meta.id.toString());
    }
    if (!meta.virtualPath.empty()) {
        if (m_byPath.contains(meta.virtualPath) || (pendingPaths != nullptr && pendingPaths->contains(meta.virtualPath))) {
            return makeError(ErrorCode::AlreadyExists, "virtual path is already registered", meta.virtualPath);
        }
    }
    if (m_byId.size() >= m_limits.maxEntries) {
        return makeError(ErrorCode::OutOfRange, "registry is full (maxEntries)");
    }
    return {};
}

u32 AssetRegistry::allocateSlotLocked(Record&& r) {
    if (!m_freeSlots.empty()) {
        const u32 slot = m_freeSlots.back();
        m_freeSlots.pop_back();
        m_slots[slot].emplace(std::move(r));
        return slot;
    }
    const u32 slot = static_cast<u32>(m_slots.size());
    m_slots.emplace_back(std::move(r));
    return slot;
}

void AssetRegistry::releaseSlotLocked(u32 slot) {
    m_slots[slot].reset();
    m_freeSlots.push_back(slot);
}

void AssetRegistry::indexLocked(u32 slot, const Record& r) {
    const auto& m = r.meta;
    m_byId.emplace(m.id, slot);
    if (!m.virtualPath.empty()) {
        m_byPath.emplace(m.virtualPath, slot);
        m_byPathOrdered.emplace(m.virtualPath, slot);
    }
    if (!m.name.empty()) {
        m_byName[m.name].push_back(slot);
    }
    m_byType[m.type()].insert(slot);
    for (const auto& t : m.tags) {
        m_byTag[t].insert(slot);
    }
    if (!m.contentHash.isZero()) {
        m_byHash[m.contentHash].push_back(slot);
    }
    if (!m.dependencies.empty()) {
        auto& deps = m_byDep[m.id];
        deps.reserve(m.dependencies.size());
        for (const auto& d : m.dependencies) {
            if (d.id.valid()) {
                deps.push_back(d.id);
                m_byRevDep[d.id].push_back(m.id);
            }
        }
        if (deps.empty()) {
            m_byDep.erase(m.id);
        }
    }
}

void AssetRegistry::unindexLocked(u32 slot, const Record& r) {
    const auto& m = r.meta;
    m_byId.erase(m.id);
    if (!m.virtualPath.empty()) {
        m_byPath.erase(m.virtualPath);
        m_byPathOrdered.erase(m.virtualPath);
    }
    if (!m.name.empty()) {
        if (auto it = m_byName.find(m.name); it != m_byName.end()) {
            eraseValue(it->second, slot);
            if (it->second.empty()) {
                m_byName.erase(it);
            }
        }
    }
    if (auto it = m_byType.find(m.type()); it != m_byType.end()) {
        it->second.erase(slot);
        if (it->second.empty()) {
            m_byType.erase(it);
        }
    }
    for (const auto& t : m.tags) {
        if (auto it = m_byTag.find(t); it != m_byTag.end()) {
            it->second.erase(slot);
            if (it->second.empty()) {
                m_byTag.erase(it);
            }
        }
    }
    if (!m.contentHash.isZero()) {
        if (auto it = m_byHash.find(m.contentHash); it != m_byHash.end()) {
            eraseValue(it->second, slot);
            if (it->second.empty()) {
                m_byHash.erase(it);
            }
        }
    }
    if (auto it = m_byDep.find(m.id); it != m_byDep.end()) {
        for (const AssetId& depId : it->second) {
            if (auto rev = m_byRevDep.find(depId); rev != m_byRevDep.end()) {
                eraseValue(rev->second, m.id);
                if (rev->second.empty()) {
                    m_byRevDep.erase(rev);
                }
            }
        }
        m_byDep.erase(it);
    }
}

void AssetRegistry::emit(std::span<const RegistryEvent> events) const {
    if (events.empty()) {
        return;
    }
    std::vector<std::shared_ptr<Listener>> listeners;
    {
        std::lock_guard lock(m_listenerMutex);
        for (const auto& [token, l] : m_listeners) {
            listeners.push_back(l);
        }
    }
    for (const auto& l : listeners) {
        for (const auto& e : events) {
            (*l)(e);
        }
    }
}

Result<void> AssetRegistry::add(AssetMetadata meta) {
    if (auto ok = prepare(meta); !ok) {
        return ok;
    }
    const AssetId id = meta.id;
    {
        std::unique_lock lock(m_mutex);
        if (auto ok = checkAddLocked(meta, nullptr); !ok) {
            return ok;
        }
        const u32 slot = allocateSlotLocked(Record{std::move(meta), AssetStatus::Available});
        indexLocked(slot, *m_slots[slot]);
        ++m_revision;
    }
    const RegistryEvent e{RegistryEventKind::Registered, id};
    emit({&e, 1});
    return {};
}

Result<void> AssetRegistry::update(AssetMetadata meta) {
    if (auto ok = prepare(meta); !ok) {
        return ok;
    }
    const AssetId id = meta.id;
    {
        std::unique_lock lock(m_mutex);
        const auto it = m_byId.find(id);
        if (it == m_byId.end()) {
            return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
        }
        const u32 slot = it->second;
        Record& rec = *m_slots[slot];
        if (!meta.virtualPath.empty() && meta.virtualPath != rec.meta.virtualPath) {
            if (const auto p = m_byPath.find(meta.virtualPath); p != m_byPath.end() && p->second != slot) {
                return makeError(ErrorCode::AlreadyExists, "virtual path belongs to another asset", meta.virtualPath);
            }
        }
        unindexLocked(slot, rec);
        rec.meta = std::move(meta);
        indexLocked(slot, rec);
        ++m_revision;
    }
    const RegistryEvent e{RegistryEventKind::Updated, id};
    emit({&e, 1});
    return {};
}

Result<void> AssetRegistry::upsert(AssetMetadata meta) {
    if (contains(meta.id)) {
        auto r = update(meta);
        if (r || r.error().code != ErrorCode::NotFound) {
            return r;
        }
    }
    return add(std::move(meta));
}

Result<void> AssetRegistry::remove(AssetId id) {
    {
        std::unique_lock lock(m_mutex);
        const auto it = m_byId.find(id);
        if (it == m_byId.end()) {
            return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
        }
        const u32 slot = it->second;
        unindexLocked(slot, *m_slots[slot]);
        releaseSlotLocked(slot);
        ++m_revision;
    }
    const RegistryEvent e{RegistryEventKind::Removed, id};
    emit({&e, 1});
    return {};
}

Result<void> AssetRegistry::addBatch(std::vector<AssetMetadata> metas) {
    for (auto& m : metas) {
        if (auto ok = prepare(m); !ok) {
            return ok;
        }
    }
    std::vector<RegistryEvent> events;
    events.reserve(metas.size());
    {
        std::unique_lock lock(m_mutex);
        if (m_byId.size() + metas.size() > m_limits.maxEntries) {
            return makeError(ErrorCode::OutOfRange, "registry would exceed maxEntries");
        }
        std::unordered_set<AssetId> ids;
        ids.reserve(metas.size());
        std::unordered_set<std::string> paths;
        paths.reserve(metas.size());
        for (const auto& m : metas) {
            if (auto ok = checkAddLocked(m, &paths); !ok) {
                return ok;
            }
            if (!ids.insert(m.id).second) {
                return makeError(ErrorCode::AlreadyExists, "duplicate id inside the batch", m.id.toString());
            }
            if (!m.virtualPath.empty()) {
                paths.insert(m.virtualPath);
            }
        }
        m_slots.reserve(m_slots.size() + metas.size());
        m_byId.reserve(m_byId.size() + metas.size());
        m_byPath.reserve(m_byPath.size() + metas.size());
        for (auto& m : metas) {
            const AssetId id = m.id;
            const u32 slot = allocateSlotLocked(Record{std::move(m), AssetStatus::Available});
            indexLocked(slot, *m_slots[slot]);
            events.push_back({RegistryEventKind::Registered, id});
        }
        ++m_revision;
    }
    emit(events);
    return {};
}

Result<void> AssetRegistry::updateBatch(std::vector<AssetMetadata> metas) {
    for (auto& m : metas) {
        if (auto ok = prepare(m); !ok) {
            return ok;
        }
    }
    std::vector<RegistryEvent> events;
    events.reserve(metas.size());
    {
        std::unique_lock lock(m_mutex);
        std::unordered_set<AssetId> batchIds;
        batchIds.reserve(metas.size());
        std::unordered_set<std::string> batchPaths;
        batchPaths.reserve(metas.size());
        std::vector<u32> targetSlots;
        targetSlots.reserve(metas.size());
        for (const auto& m : metas) {
            if (!batchIds.insert(m.id).second) {
                return makeError(ErrorCode::InvalidArgument, "duplicate id inside updateBatch", m.id.toString());
            }
            const auto it = m_byId.find(m.id);
            if (it == m_byId.end()) {
                return makeError(ErrorCode::NotFound, "asset is not registered", m.id.toString());
            }
            targetSlots.push_back(it->second);
            if (!m.virtualPath.empty() && !batchPaths.insert(m.virtualPath).second) {
                return makeError(ErrorCode::AlreadyExists, "duplicate virtual path inside updateBatch", m.virtualPath);
            }
        }
        // 배치 내 경로가 배치 밖의 다른 에셋 경로와 충돌하는지 검증
        for (usize i = 0; i < metas.size(); ++i) {
            const auto& m = metas[i];
            if (!m.virtualPath.empty()) {
                if (const auto p = m_byPath.find(m.virtualPath); p != m_byPath.end()) {
                    const AssetId ownerId = m_slots[p->second]->meta.id;
                    if (!batchIds.contains(ownerId)) {
                        return makeError(ErrorCode::AlreadyExists, "virtual path belongs to another asset", m.virtualPath);
                    }
                }
            }
        }
        // 1단계: 기존 색인 일괄 제거 (배치 내 경로 교환 지원)
        for (const u32 slot : targetSlots) {
            unindexLocked(slot, *m_slots[slot]);
        }
        // 2단계: 메타데이터 교체 및 재색인
        for (usize i = 0; i < metas.size(); ++i) {
            const u32 slot = targetSlots[i];
            const AssetId id = metas[i].id;
            m_slots[slot]->meta = std::move(metas[i]);
            indexLocked(slot, *m_slots[slot]);
            events.push_back({RegistryEventKind::Updated, id});
        }
        ++m_revision;
    }
    emit(events);
    return {};
}

Result<void> AssetRegistry::removeBatch(std::span<const AssetId> ids) {
    std::vector<RegistryEvent> events;
    {
        std::unique_lock lock(m_mutex);
        std::unordered_set<AssetId> seen;
        seen.reserve(ids.size());
        for (const auto& id : ids) {
            if (!m_byId.contains(id)) {
                return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
            }
            if (!seen.insert(id).second) {
                return makeError(ErrorCode::InvalidArgument, "duplicate id inside the batch", id.toString());
            }
        }
        for (const auto& id : ids) {
            const u32 slot = m_byId.at(id);
            unindexLocked(slot, *m_slots[slot]);
            releaseSlotLocked(slot);
            events.push_back({RegistryEventKind::Removed, id});
        }
        ++m_revision;
    }
    emit(events);
    return {};
}

void AssetRegistry::clear() {
    std::vector<RegistryEvent> events;
    {
        std::unique_lock lock(m_mutex);
        events.reserve(m_byId.size());
        for (const auto& [id, slot] : m_byId) {
            events.push_back({RegistryEventKind::Removed, id});
        }
        m_slots.clear();
        m_freeSlots.clear();
        m_byId.clear();
        m_byPath.clear();
        m_byPathOrdered.clear();
        m_byName.clear();
        m_byType.clear();
        m_byTag.clear();
        m_byHash.clear();
        m_byDep.clear();
        m_byRevDep.clear();
        ++m_revision;
    }
    emit(events);
}

std::optional<AssetMetadata> AssetRegistry::find(AssetId id) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byId.find(id);
    if (it == m_byId.end()) {
        return std::nullopt;
    }
    return m_slots[it->second]->meta;
}

std::optional<AssetId> AssetRegistry::idForPath(std::string_view virtualPath) const {
    auto p = VirtualPath::parse(virtualPath, m_limits);
    if (!p) {
        return std::nullopt;
    }
    std::shared_lock lock(m_mutex);
    const auto it = m_byPath.find(p->toString());
    if (it == m_byPath.end()) {
        return std::nullopt;
    }
    return m_slots[it->second]->meta.id;
}

std::optional<AssetMetadata> AssetRegistry::findByPath(std::string_view virtualPath) const {
    auto p = VirtualPath::parse(virtualPath, m_limits);
    if (!p) {
        return std::nullopt;
    }
    std::shared_lock lock(m_mutex);
    const auto it = m_byPath.find(p->toString());
    if (it == m_byPath.end()) {
        return std::nullopt;
    }
    return m_slots[it->second]->meta;
}

std::vector<AssetId> AssetRegistry::findByName(std::string_view name) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byName.find(std::string(name));
    if (it == m_byName.end()) {
        return {};
    }
    std::vector<AssetId> out;
    out.reserve(it->second.size());
    for (const u32 slot : it->second) {
        out.push_back(m_slots[slot]->meta.id);
    }
    return out;
}

std::vector<AssetId> AssetRegistry::findByType(AssetTypeId type) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byType.find(type);
    if (it == m_byType.end()) {
        return {};
    }
    std::vector<AssetId> out;
    out.reserve(it->second.size());
    for (const u32 slot : it->second) {
        out.push_back(m_slots[slot]->meta.id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<AssetId> AssetRegistry::findByTag(std::string_view tag) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byTag.find(std::string(tag));
    if (it == m_byTag.end()) {
        return {};
    }
    std::vector<AssetId> out;
    out.reserve(it->second.size());
    for (const u32 slot : it->second) {
        out.push_back(m_slots[slot]->meta.id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<AssetId> AssetRegistry::findByPrefix(std::string_view pathPrefix) const {
    std::string prefix(pathPrefix);
    if (!prefix.empty()) {
        if (auto p = VirtualPath::parse(prefix, m_limits)) {
            prefix = p->toString();
        }
    }
    std::shared_lock lock(m_mutex);
    std::vector<AssetId> out;
    if (prefix.empty()) {
        out.reserve(m_byPathOrdered.size());
        for (const auto& [path, slot] : m_byPathOrdered) {
            out.push_back(m_slots[slot]->meta.id);
        }
        return out;
    }
    for (auto it = m_byPathOrdered.lower_bound(prefix); it != m_byPathOrdered.end(); ++it) {
        if (!it->first.starts_with(prefix)) {
            break;
        }
        if (pathHasPrefix(it->first, prefix)) {
            out.push_back(m_slots[it->second]->meta.id);
        }
    }
    return out;
}

std::vector<AssetId> AssetRegistry::findByHash(const ContentHash& hash) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byHash.find(hash);
    if (it == m_byHash.end()) {
        return {};
    }
    std::vector<AssetId> out;
    out.reserve(it->second.size());
    for (const u32 slot : it->second) {
        out.push_back(m_slots[slot]->meta.id);
    }
    return out;
}

std::vector<AssetId> AssetRegistry::findDependencies(AssetId id) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byDep.find(id);
    if (it == m_byDep.end()) {
        return {};
    }
    auto out = it->second;
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<AssetId> AssetRegistry::findDependents(AssetId id) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byRevDep.find(id);
    if (it == m_byRevDep.end()) {
        return {};
    }
    auto out = it->second;
    std::sort(out.begin(), out.end());
    return out;
}

bool AssetRegistry::contains(AssetId id) const {
    std::shared_lock lock(m_mutex);
    return m_byId.contains(id);
}

std::vector<AssetMetadata> AssetRegistry::query(const AssetQuery& q) const {
    std::shared_lock lock(m_mutex);
    // 1) type · tags 색인 집합 수집 (하나라도 비어 있으면 즉시 반환)
    axiontela::SmallVector<const std::unordered_set<u32>*, 8> sets;
    if (q.type) {
        const auto it = m_byType.find(*q.type);
        if (it == m_byType.end() || it->second.empty()) {
            return {};
        }
        sets.push_back(&it->second);
    }
    for (const auto& t : q.tags) {
        const auto it = m_byTag.find(t);
        if (it == m_byTag.end() || it->second.empty()) {
            return {};
        }
        sets.push_back(&it->second);
    }

    // 가장 작은 집합을 맨 앞으로 (교집합 비용 최소화)
    if (sets.size() > 1) {
        std::sort(sets.begin(), sets.end(), [](const auto* a, const auto* b) { return a->size() < b->size(); });
    }

    auto matchesExtra = [&](const Record& r) {
        const auto& m = r.meta;
        if (!q.nameContains.empty() && m.name.find(q.nameContains) == std::string::npos) {
            return false;
        }
        if (!q.pathPrefix.empty() && !pathHasPrefix(m.virtualPath, q.pathPrefix)) {
            return false;
        }
        for (const auto& [k, v] : q.properties) {
            const auto it = m.properties.find(k);
            if (it == m.properties.end() || it->second != v) {
                return false;
            }
        }
        if (q.status && r.status != *q.status) {
            return false;
        }
        return true;
    };

    std::vector<const AssetMetadata*> hits;
    if (!sets.empty()) {
        const auto& primary = *sets[0];
        hits.reserve(std::min<usize>(primary.size(), q.limit != 0 ? q.limit : primary.size()));
        for (const u32 slot : primary) {
            bool inAll = true;
            for (usize i = 1; i < sets.size(); ++i) {
                if (!sets[i]->contains(slot)) {
                    inAll = false;
                    break;
                }
            }
            if (!inAll) {
                continue;
            }
            const Record& r = *m_slots[slot];
            if (matchesExtra(r)) {
                hits.push_back(&r.meta);
            }
        }
    } else if (!q.pathPrefix.empty()) {
        // 경로 접두사 색인 활용: O(log N + K)
        for (auto it = m_byPathOrdered.lower_bound(q.pathPrefix); it != m_byPathOrdered.end(); ++it) {
            if (!it->first.starts_with(q.pathPrefix)) {
                break;
            }
            if (!pathHasPrefix(it->first, q.pathPrefix)) {
                continue;
            }
            const Record& r = *m_slots[it->second];
            if (matchesExtra(r)) {
                hits.push_back(&r.meta);
            }
        }
    } else {
        hits.reserve(q.limit != 0 ? std::min<usize>(m_byId.size(), q.limit) : m_byId.size());
        for (const auto& opt : m_slots) {
            if (opt && matchesExtra(*opt)) {
                hits.push_back(&opt->meta);
            }
        }
    }

    auto cmp = [](const AssetMetadata* a, const AssetMetadata* b) {
        if (a->virtualPath.empty() != b->virtualPath.empty()) {
            return !a->virtualPath.empty();
        }
        if (a->virtualPath != b->virtualPath) {
            return a->virtualPath < b->virtualPath;
        }
        return a->id < b->id;
    };
    if (q.limit != 0 && hits.size() > q.limit) {
        std::partial_sort(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(q.limit), hits.end(), cmp);
        hits.resize(q.limit);
    } else {
        std::sort(hits.begin(), hits.end(), cmp);
    }
    std::vector<AssetMetadata> out;
    out.reserve(hits.size());
    for (const auto* m : hits) {
        out.push_back(*m);
    }
    return out;
}

std::vector<AssetId> AssetRegistry::list() const {
    std::shared_lock lock(m_mutex);
    std::vector<AssetId> out;
    out.reserve(m_byId.size());
    for (const auto& [id, slot] : m_byId) {
        out.push_back(id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

usize AssetRegistry::size() const {
    std::shared_lock lock(m_mutex);
    return m_byId.size();
}

std::vector<std::vector<AssetId>> AssetRegistry::duplicateGroups() const {
    std::shared_lock lock(m_mutex);
    std::vector<std::vector<AssetId>> out;
    for (const auto& [hash, slots] : m_byHash) {
        if (slots.size() > 1) {
            std::vector<AssetId> sorted;
            sorted.reserve(slots.size());
            for (const u32 slot : slots) {
                sorted.push_back(m_slots[slot]->meta.id);
            }
            std::sort(sorted.begin(), sorted.end());
            out.push_back(std::move(sorted));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

Result<void> AssetRegistry::setStatus(AssetId id, AssetStatus status) {
    bool changed = false;
    {
        std::unique_lock lock(m_mutex);
        const auto it = m_byId.find(id);
        if (it == m_byId.end()) {
            return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
        }
        Record& rec = *m_slots[it->second];
        changed = rec.status != status;
        rec.status = status;
        if (changed) {
            ++m_revision;
        }
    }
    if (changed) {
        const RegistryEvent e{RegistryEventKind::StatusChanged, id};
        emit({&e, 1});
    }
    return {};
}

std::optional<AssetStatus> AssetRegistry::status(AssetId id) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byId.find(id);
    if (it == m_byId.end()) {
        return std::nullopt;
    }
    return m_slots[it->second]->status;
}

u64 AssetRegistry::revision() const {
    std::shared_lock lock(m_mutex);
    return m_revision;
}

u64 AssetRegistry::subscribe(Listener listener) {
    std::lock_guard lock(m_listenerMutex);
    const u64 token = m_nextToken++;
    m_listeners.emplace_back(token, std::make_shared<Listener>(std::move(listener)));
    return token;
}

void AssetRegistry::unsubscribe(u64 token) {
    std::lock_guard lock(m_listenerMutex);
    std::erase_if(m_listeners, [&](const auto& p) { return p.first == token; });
}

} // namespace thesoryta
