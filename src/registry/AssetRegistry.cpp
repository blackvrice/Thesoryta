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
    if (m_records.contains(meta.id)) {
        return makeError(ErrorCode::AlreadyExists, "asset id is already registered", meta.id.toString());
    }
    if (!meta.virtualPath.empty()) {
        if (m_byPath.contains(meta.virtualPath) || (pendingPaths != nullptr && pendingPaths->contains(meta.virtualPath))) {
            return makeError(ErrorCode::AlreadyExists, "virtual path is already registered", meta.virtualPath);
        }
    }
    if (m_records.size() >= m_limits.maxEntries) {
        return makeError(ErrorCode::OutOfRange, "registry is full (maxEntries)");
    }
    return {};
}

void AssetRegistry::indexLocked(const Record& r) {
    const auto& m = r.meta;
    if (!m.virtualPath.empty()) {
        m_byPath.emplace(m.virtualPath, m.id);
    }
    if (!m.name.empty()) {
        m_byName[m.name].push_back(m.id);
    }
    m_byType[m.type()].insert(m.id);
    for (const auto& t : m.tags) {
        m_byTag[t].insert(m.id);
    }
    if (!m.contentHash.isZero()) {
        m_byHash[m.contentHash].push_back(m.id);
    }
}

void AssetRegistry::unindexLocked(const Record& r) {
    const auto& m = r.meta;
    if (!m.virtualPath.empty()) {
        m_byPath.erase(m.virtualPath);
    }
    if (!m.name.empty()) {
        if (auto it = m_byName.find(m.name); it != m_byName.end()) {
            eraseValue(it->second, m.id);
            if (it->second.empty()) {
                m_byName.erase(it);
            }
        }
    }
    if (auto it = m_byType.find(m.type()); it != m_byType.end()) {
        it->second.erase(m.id);
        if (it->second.empty()) {
            m_byType.erase(it);
        }
    }
    for (const auto& t : m.tags) {
        if (auto it = m_byTag.find(t); it != m_byTag.end()) {
            it->second.erase(m.id);
            if (it->second.empty()) {
                m_byTag.erase(it);
            }
        }
    }
    if (!m.contentHash.isZero()) {
        if (auto it = m_byHash.find(m.contentHash); it != m_byHash.end()) {
            eraseValue(it->second, m.id);
            if (it->second.empty()) {
                m_byHash.erase(it);
            }
        }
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
        Record r{std::move(meta), AssetStatus::Available};
        indexLocked(r);
        m_records.emplace(id, std::move(r));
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
        const auto it = m_records.find(id);
        if (it == m_records.end()) {
            return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
        }
        if (!meta.virtualPath.empty() && meta.virtualPath != it->second.meta.virtualPath) {
            if (const auto p = m_byPath.find(meta.virtualPath); p != m_byPath.end() && p->second != id) {
                return makeError(ErrorCode::AlreadyExists, "virtual path belongs to another asset", meta.virtualPath);
            }
        }
        unindexLocked(it->second);
        it->second.meta = std::move(meta);
        indexLocked(it->second);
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
        const auto it = m_records.find(id);
        if (it == m_records.end()) {
            return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
        }
        unindexLocked(it->second);
        m_records.erase(it);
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
        if (m_records.size() + metas.size() > m_limits.maxEntries) {
            return makeError(ErrorCode::OutOfRange, "registry would exceed maxEntries");
        }
        std::unordered_set<AssetId> ids;
        std::unordered_set<std::string> paths;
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
        for (auto& m : metas) {
            const AssetId id = m.id;
            Record r{std::move(m), AssetStatus::Available};
            indexLocked(r);
            m_records.emplace(id, std::move(r));
            events.push_back({RegistryEventKind::Registered, id});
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
        for (const auto& id : ids) {
            if (!m_records.contains(id)) {
                return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
            }
            if (!seen.insert(id).second) {
                return makeError(ErrorCode::InvalidArgument, "duplicate id inside the batch", id.toString());
            }
        }
        for (const auto& id : ids) {
            const auto it = m_records.find(id);
            unindexLocked(it->second);
            m_records.erase(it);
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
        for (const auto& [id, r] : m_records) {
            events.push_back({RegistryEventKind::Removed, id});
        }
        m_records.clear();
        m_byPath.clear();
        m_byName.clear();
        m_byType.clear();
        m_byTag.clear();
        m_byHash.clear();
        ++m_revision;
    }
    emit(events);
}

std::optional<AssetMetadata> AssetRegistry::find(AssetId id) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_records.find(id);
    if (it == m_records.end()) {
        return std::nullopt;
    }
    return it->second.meta;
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
    return it->second;
}

std::optional<AssetMetadata> AssetRegistry::findByPath(std::string_view virtualPath) const {
    const auto id = idForPath(virtualPath);
    return id ? find(*id) : std::nullopt;
}

std::vector<AssetId> AssetRegistry::findByName(std::string_view name) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byName.find(std::string(name));
    return it == m_byName.end() ? std::vector<AssetId>{} : it->second;
}

std::vector<AssetId> AssetRegistry::findByHash(const ContentHash& hash) const {
    std::shared_lock lock(m_mutex);
    const auto it = m_byHash.find(hash);
    return it == m_byHash.end() ? std::vector<AssetId>{} : it->second;
}

bool AssetRegistry::contains(AssetId id) const {
    std::shared_lock lock(m_mutex);
    return m_records.contains(id);
}

std::vector<AssetMetadata> AssetRegistry::query(const AssetQuery& q) const {
    std::shared_lock lock(m_mutex);
    // 가장 좁은 색인에서 후보를 고른다
    const std::unordered_set<AssetId>* narrow = nullptr;
    static const std::unordered_set<AssetId> kEmpty;
    if (q.type) {
        const auto it = m_byType.find(*q.type);
        narrow = it == m_byType.end() ? &kEmpty : &it->second;
    }
    for (const auto& t : q.tags) {
        const auto it = m_byTag.find(t);
        const auto* set = it == m_byTag.end() ? &kEmpty : &it->second;
        if (narrow == nullptr || set->size() < narrow->size()) {
            narrow = set;
        }
    }
    auto matches = [&](const Record& r) {
        const auto& m = r.meta;
        if (q.type && m.type() != *q.type) {
            return false;
        }
        for (const auto& t : q.tags) {
            if (!std::binary_search(m.tags.begin(), m.tags.end(), t)) {
                return false;
            }
        }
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
    if (narrow != nullptr) {
        for (const auto& id : *narrow) {
            const auto& r = m_records.at(id);
            if (matches(r)) {
                hits.push_back(&r.meta);
            }
        }
    } else {
        for (const auto& [id, r] : m_records) {
            if (matches(r)) {
                hits.push_back(&r.meta);
            }
        }
    }
    std::sort(hits.begin(), hits.end(), [](const AssetMetadata* a, const AssetMetadata* b) {
        if (a->virtualPath.empty() != b->virtualPath.empty()) {
            return !a->virtualPath.empty();
        }
        if (a->virtualPath != b->virtualPath) {
            return a->virtualPath < b->virtualPath;
        }
        return a->id < b->id;
    });
    if (q.limit != 0 && hits.size() > q.limit) {
        hits.resize(q.limit);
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
    out.reserve(m_records.size());
    for (const auto& [id, r] : m_records) {
        out.push_back(id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

usize AssetRegistry::size() const {
    std::shared_lock lock(m_mutex);
    return m_records.size();
}

std::vector<std::vector<AssetId>> AssetRegistry::duplicateGroups() const {
    std::shared_lock lock(m_mutex);
    std::vector<std::vector<AssetId>> out;
    for (const auto& [hash, ids] : m_byHash) {
        if (ids.size() > 1) {
            auto sorted = ids;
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
        const auto it = m_records.find(id);
        if (it == m_records.end()) {
            return makeError(ErrorCode::NotFound, "asset is not registered", id.toString());
        }
        changed = it->second.status != status;
        it->second.status = status;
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
    const auto it = m_records.find(id);
    if (it == m_records.end()) {
        return std::nullopt;
    }
    return it->second.status;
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
