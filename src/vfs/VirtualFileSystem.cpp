#include <thesoryta/vfs/VirtualFileSystem.hpp>

#include <algorithm>
#include <functional>
#include <map>
#include <mutex>
#include <unordered_set>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace {

// mountPoint 가 path 를 담으면 저장소 안 상대 경로
std::optional<std::string> relativeTo(const VirtualPath& mountPoint, const VirtualPath& path) {
    if (!path.startsWith(mountPoint)) {
        return std::nullopt;
    }
    if (mountPoint.path().empty()) {
        return path.path();
    }
    if (path.path().size() == mountPoint.path().size()) {
        return std::string{};
    }
    return path.path().substr(mountPoint.path().size() + 1);
}

} // namespace

Result<MountId> VirtualFileSystem::mount(std::string_view mountPoint, std::shared_ptr<IFileProvider> provider,
                                         MountOptions options) {
    if (!provider) {
        return makeError(ErrorCode::InvalidArgument, "mount: provider is null", std::string(mountPoint));
    }
    auto point = VirtualPath::parse(mountPoint, m_limits);
    if (!point) {
        return std::unexpected(point.error());
    }
    std::unique_lock lock(m_mutex);
    for (const auto& a : m_aliases) {
        if (a.first == point->scheme()) {
            return makeError(ErrorCode::AlreadyExists, "scheme is an alias; mount the target instead", point->scheme());
        }
    }
    Mount m{MountId{m_nextId++}, std::move(*point), std::move(options), std::move(provider), 0};
    m.order = m.id.value;
    m_mounts.push_back(std::move(m));
    std::stable_sort(m_mounts.begin(), m_mounts.end(), [](const Mount& a, const Mount& b) {
        if (a.options.priority != b.options.priority) {
            return a.options.priority > b.options.priority;
        }
        if (a.point.path().size() != b.point.path().size()) {
            return a.point.path().size() > b.point.path().size();
        }
        return a.order > b.order;
    });
    m_revision.fetch_add(1, std::memory_order_release);
    return MountId{m_nextId - 1};
}

Result<void> VirtualFileSystem::unmount(MountId id) {
    std::unique_lock lock(m_mutex);
    const auto it = std::find_if(m_mounts.begin(), m_mounts.end(), [&](const Mount& m) { return m.id == id; });
    if (it == m_mounts.end()) {
        return makeError(ErrorCode::NotFound, "unmount: no such mount");
    }
    m_mounts.erase(it);
    m_revision.fetch_add(1, std::memory_order_release);
    return {};
}

std::vector<MountInfo> VirtualFileSystem::mounts() const {
    std::shared_lock lock(m_mutex);
    std::vector<MountInfo> out;
    out.reserve(m_mounts.size());
    for (const auto& m : m_mounts) {
        out.push_back(MountInfo{m.id, m.point, m.options, std::string(m.provider->kind())});
    }
    return out;
}

Result<void> VirtualFileSystem::addAlias(std::string_view aliasScheme, std::string_view target) {
    auto probe = VirtualPath::make(aliasScheme, "", m_limits);
    if (!probe) {
        return std::unexpected(probe.error());
    }
    auto t = VirtualPath::parse(target, m_limits);
    if (!t) {
        return std::unexpected(t.error());
    }
    if (t->scheme() == probe->scheme()) {
        return makeError(ErrorCode::InvalidArgument, "alias points to itself", std::string(aliasScheme));
    }
    std::unique_lock lock(m_mutex);
    for (const auto& m : m_mounts) {
        if (m.point.scheme() == probe->scheme()) {
            return makeError(ErrorCode::AlreadyExists, "scheme already has mounts", probe->scheme());
        }
    }
    for (auto& a : m_aliases) {
        if (a.first == probe->scheme()) {
            a.second = std::move(*t);
            m_revision.fetch_add(1, std::memory_order_release);
            return {};
        }
    }
    m_aliases.emplace_back(probe->scheme(), std::move(*t));
    m_revision.fetch_add(1, std::memory_order_release);
    return {};
}

Result<void> VirtualFileSystem::removeAlias(std::string_view aliasScheme) {
    std::unique_lock lock(m_mutex);
    const auto it = std::find_if(m_aliases.begin(), m_aliases.end(), [&](const auto& a) { return a.first == aliasScheme; });
    if (it == m_aliases.end()) {
        return makeError(ErrorCode::NotFound, "no such alias", std::string(aliasScheme));
    }
    m_aliases.erase(it);
    m_revision.fetch_add(1, std::memory_order_release);
    return {};
}

Result<VirtualPath> VirtualFileSystem::canonical(std::string_view path) const {
    auto p = VirtualPath::parse(path, m_limits);
    if (!p) {
        return p;
    }
    std::shared_lock lock(m_mutex);
    for (int depth = 0; depth < 8; ++depth) {
        const auto it =
            std::find_if(m_aliases.begin(), m_aliases.end(), [&](const auto& a) { return a.first == p->scheme(); });
        if (it == m_aliases.end()) {
            return p;
        }
        auto joined = it->second.join(p->path(), m_limits);
        if (!joined) {
            return joined;
        }
        p = std::move(joined);
    }
    return makeError(ErrorCode::InvalidArgument, "alias chain is too long (cycle?)", std::string(path));
}

axiontela::SmallVector<VirtualFileSystem::Candidate, 8> VirtualFileSystem::candidates(const VirtualPath& path) const {
    axiontela::SmallVector<Candidate, 8> out;
    std::shared_lock lock(m_mutex);
    for (const auto& m : m_mounts) {
        if (m.point.scheme() != path.scheme()) {
            continue;
        }
        if (auto rel = relativeTo(m.point, path)) {
            out.push_back(Candidate{m.provider, std::move(*rel), m.id, m.options.readOnly});
        }
    }
    return out;
}

Result<ResolvedPath> VirtualFileSystem::resolve(std::string_view path) const {
    auto p = canonical(path);
    if (!p) {
        return std::unexpected(p.error());
    }
    for (auto& c : candidates(*p)) {
        // 패치 오버레이 삭제 표시: 상위 마운트가 경로를 숨기면 하위 마운트를 탐색하지 않는다
        if (c.provider->hides(c.relative)) {
            return makeError(ErrorCode::NotFound, "path hidden by patch tombstone", p->toString());
        }
        auto st = c.provider->stat(c.relative);
        if (st) {
            return ResolvedPath{*p, c.id, std::move(c.relative), std::move(c.provider)};
        }
        if (st.error().code != ErrorCode::NotFound) {
            return std::unexpected(st.error());
        }
    }
    return makeError(ErrorCode::NotFound, "no mount provides this path", p->toString());
}

Result<FileInfo> VirtualFileSystem::stat(std::string_view path) const {
    auto r = resolve(path);
    if (!r) {
        return std::unexpected(r.error());
    }
    return r->provider->stat(r->relative);
}

bool VirtualFileSystem::exists(std::string_view path) const {
    return resolve(path).has_value();
}

Result<std::unique_ptr<IFile>> VirtualFileSystem::open(std::string_view path) const {
    auto p = canonical(path);
    if (!p) {
        return std::unexpected(p.error());
    }
    for (auto& c : candidates(*p)) {
        if (c.provider->hides(c.relative)) {
            return makeError(ErrorCode::NotFound, "file hidden by patch tombstone", p->toString());
        }
        auto f = c.provider->open(c.relative);
        if (f) {
            return f;
        }
        if (f.error().code != ErrorCode::NotFound) {
            return f;
        }
    }
    return makeError(ErrorCode::NotFound, "file not found in any mount", p->toString());
}

Result<std::vector<u8>> VirtualFileSystem::readAll(std::string_view path) const {
    auto f = open(path);
    if (!f) {
        return std::unexpected(f.error());
    }
    auto bytes = readWhole(**f, m_limits.maxFileBytes);
    if (!bytes) {
        Error e = bytes.error();
        if (e.context.empty()) {
            e.context = std::string(path);
        }
        return std::unexpected(std::move(e));
    }
    return bytes;
}

Result<std::string> VirtualFileSystem::readText(std::string_view path) const {
    auto bytes = readAll(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

Result<std::vector<u8>> VirtualFileSystem::readRange(std::string_view path, u64 offset, u64 size) const {
    auto f = open(path);
    if (!f) {
        return std::unexpected(f.error());
    }
    const u64 total = (*f)->size();
    if (offset > total || size > total - offset) {
        return makeError(ErrorCode::OutOfRange, "range is outside the file", std::string(path));
    }
    if (size > m_limits.maxFileBytes) {
        return makeError(ErrorCode::OutOfRange, "range is larger than maxFileBytes", std::string(path));
    }
    std::vector<u8> out(static_cast<usize>(size));
    if (auto ok = readExact(**f, offset, out); !ok) {
        return std::unexpected(ok.error());
    }
    return out;
}

Result<void> VirtualFileSystem::listInto(const VirtualPath& dir, bool recursive, u32 depth,
                                         std::vector<DirListing>& out) const {
    if (depth > m_limits.maxPathDepth) {
        return makeError(ErrorCode::OutOfRange, "directory tree is deeper than the limit", dir.toString());
    }
    std::map<std::string, DirEntry, std::less<>> merged; // 이름 → 우선순위가 가장 높은 마운트의 항목
    std::unordered_set<std::string> hidden;              // 상위 패치 마운트에서 삭제 표시된 이름
    bool any = false;
    for (auto& c : candidates(dir)) {
        if (c.provider->hides(c.relative)) {
            break;
        }
        auto entries = c.provider->list(c.relative);
        if (!entries) {
            if (entries.error().code != ErrorCode::NotFound) {
                return std::unexpected(entries.error());
            }
        } else {
            any = true;
            for (auto& e : *entries) {
                if (!hidden.contains(e.name)) {
                    merged.try_emplace(e.name, std::move(e));
                }
            }
        }
        // 이 마운트에서 삭제 표시된 직계 항목은 하위 마운트에서 보이지 않게 가린다
        for (auto& name : c.provider->hiddenChildren(c.relative)) {
            if (!merged.contains(name)) {
                hidden.insert(std::move(name));
            }
        }
    }
    // 마운트 지점 자체가 목록 안의 하위 폴더가 될 수 있다 (assets://textures 마운트 → assets:// 목록에 textures)
    {
        std::shared_lock lock(m_mutex);
        for (const auto& m : m_mounts) {
            if (m.point.scheme() != dir.scheme() || m.point.path().size() <= dir.path().size()) {
                continue;
            }
            if (!m.point.startsWith(dir)) {
                continue;
            }
            std::string_view rest = std::string_view(m.point.path()).substr(dir.path().empty() ? 0 : dir.path().size() + 1);
            const std::string_view first = rest.substr(0, rest.find('/'));
            if (!hidden.contains(std::string(first))) {
                merged.try_emplace(std::string(first), DirEntry{std::string(first), true, 0});
                any = true;
            }
        }
    }
    if (!any) {
        return makeError(ErrorCode::NotFound, "directory not found in any mount", dir.toString());
    }
    for (auto& [name, e] : merged) {
        auto child = dir.join(name, m_limits);
        if (!child) {
            continue;
        }
        out.push_back(DirListing{*child, e.directory, e.size});
        if (recursive && e.directory) {
            if (auto ok = listInto(*child, true, depth + 1, out); !ok && ok.error().code != ErrorCode::NotFound) {
                return ok;
            }
        }
    }
    return {};
}

Result<std::vector<DirListing>> VirtualFileSystem::list(std::string_view dir, bool recursive) const {
    auto p = canonical(dir);
    if (!p) {
        return std::unexpected(p.error());
    }
    std::vector<DirListing> out;
    if (auto ok = listInto(*p, recursive, 0, out); !ok) {
        return std::unexpected(ok.error());
    }
    return out;
}

Result<void> VirtualFileSystem::write(std::string_view path, std::span<const u8> bytes) {
    auto p = canonical(path);
    if (!p) {
        return std::unexpected(p.error());
    }
    for (auto& c : candidates(*p)) {
        if (c.readOnly || !c.provider->writable()) {
            continue;
        }
        return c.provider->write(c.relative, bytes);
    }
    return makeError(ErrorCode::PermissionDenied, "no writable mount for this path", p->toString());
}

Result<void> VirtualFileSystem::writeText(std::string_view path, std::string_view text) {
    return write(path, std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size()));
}

Result<void> VirtualFileSystem::remove(std::string_view path) {
    auto p = canonical(path);
    if (!p) {
        return std::unexpected(p.error());
    }
    for (auto& c : candidates(*p)) {
        if (c.readOnly || !c.provider->writable()) {
            continue;
        }
        auto r = c.provider->remove(c.relative);
        if (r || r.error().code != ErrorCode::NotFound) {
            return r;
        }
    }
    return makeError(ErrorCode::NotFound, "no writable mount has this file", p->toString());
}

} // namespace thesoryta
