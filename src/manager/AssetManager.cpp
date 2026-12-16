#include <thesoryta/manager/AssetManager.hpp>

#include <algorithm>
#include <exception>
#include <set>
#include <thread>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/registry/AssetRegistry.hpp>
#include <thesoryta/registry/FormatDetection.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>
#include <thesoryta/watcher/FileWatcher.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

std::string_view assetStateName(AssetState s) noexcept {
    switch (s) {
    case AssetState::Unloaded:
        return "unloaded";
    case AssetState::Queued:
        return "queued";
    case AssetState::Loading:
        return "loading";
    case AssetState::Ready:
        return "ready";
    case AssetState::Failed:
        return "failed";
    case AssetState::Reloading:
        return "reloading";
    case AssetState::Cancelled:
        return "cancelled";
    }
    return "unknown";
}

std::string_view assetEventKindName(AssetEventKind k) noexcept {
    switch (k) {
    case AssetEventKind::Loaded:
        return "loaded";
    case AssetEventKind::Failed:
        return "failed";
    case AssetEventKind::Reloaded:
        return "reloaded";
    case AssetEventKind::ReloadFailed:
        return "reload-failed";
    case AssetEventKind::Unloaded:
        return "unloaded";
    case AssetEventKind::Cancelled:
        return "cancelled";
    }
    return "unknown";
}

struct AssetManager::Request {
    SlotKey key{AssetId{}, typeid(void)};
    u64 generation = 0;
    std::shared_ptr<detail::AssetSlot> slot;
    const IAssetLoader* loader = nullptr;
    std::string path;
    std::string typeName;
    std::optional<AssetMetadata> metadata;
    std::vector<std::pair<AssetId, std::shared_ptr<detail::AssetSlot>>> dependencies;
    bool reload = false;
    LoadPriority priority = LoadPriority::Normal;
    std::atomic<bool> cancelled{false};
};

struct AssetManager::Completion {
    SlotKey key{AssetId{}, typeid(void)};
    u64 generation = 0;
    bool reload = false;
    Result<LoadResult> result;
};

namespace {

std::string extensionOf(std::string_view path) {
    const usize slash = path.rfind('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const usize dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return {};
    }
    std::string ext(name.substr(dot + 1));
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

int priorityKey(LoadPriority p) {
    return -static_cast<int>(p);
}

axiontela::TaskPriority toAxiontelaPriority(LoadPriority p) noexcept {
    switch (p) {
    case LoadPriority::Critical:
    case LoadPriority::High:
        return axiontela::TaskPriority::High;
    case LoadPriority::Normal:
        return axiontela::TaskPriority::Normal;
    case LoadPriority::Low:
    case LoadPriority::Background:
        return axiontela::TaskPriority::Low;
    }
    return axiontela::TaskPriority::Normal;
}

} // namespace

AssetManager::AssetManager(AssetManagerOptions options)
    : m_options(std::move(options)), m_group(std::make_unique<axiontela::JobGroup>()) {}

AssetManager::~AssetManager() {
    {
        std::lock_guard lock(m_mutex);
        m_queue.clear();
        m_waiting.clear();
        for (auto& [key, info] : m_slots) {
            if (auto req = info.active.lock()) {
                req->cancelled.store(true, std::memory_order_release);
            }
        }
    }
    m_group->wait();
}

Result<std::unique_ptr<AssetManager>> AssetManager::create(AssetManagerOptions options) {
    if (!options.vfs) {
        return makeError(ErrorCode::InvalidArgument, "AssetManager needs a VirtualFileSystem");
    }
    if (options.maxConcurrentLoads == 0 || options.maxConcurrentLoads > options.limits.maxConcurrentLoads) {
        return makeError(ErrorCode::InvalidArgument, "maxConcurrentLoads must be between 1 and limits.maxConcurrentLoads");
    }
    const bool defaults = options.registerDefaultLoaders;
    auto m = std::make_unique<AssetManager>(std::move(options));
    if (defaults) {
        (void)m->addLoader(std::make_shared<TextLoader>());
        (void)m->addLoader(std::make_shared<BinaryLoader>());
    }
    return m;
}

Result<void> AssetManager::addLoader(std::shared_ptr<const IAssetLoader> loader) {
    if (!loader) {
        return makeError(ErrorCode::InvalidArgument, "loader is null");
    }
    auto names = loader->typeNames();
    if (names.empty()) {
        return makeError(ErrorCode::InvalidArgument, "loader declares no asset types", std::string(loader->name()));
    }
    std::lock_guard lock(m_mutex);
    for (const auto& e : m_loaders) {
        if (e.loader->name() == loader->name()) {
            return makeError(ErrorCode::AlreadyExists, "a loader with this name is registered", std::string(loader->name()));
        }
    }
    m_loaders.push_back({std::move(loader), std::move(names)});
    return {};
}

const IAssetLoader* AssetManager::pickLoader(std::type_index type, std::string_view typeName) const {
    const IAssetLoader* wildcard = nullptr;
    for (const auto& e : m_loaders) {
        if (e.loader->resultType() != type) {
            continue;
        }
        for (const auto& n : e.typeNames) {
            if (n == typeName) {
                return e.loader.get();
            }
            if (n == "*" && wildcard == nullptr) {
                wildcard = e.loader.get();
            }
        }
    }
    return wildcard;
}

const IAssetLoader* AssetManager::defaultLoaderFor(std::string_view typeName) const {
    for (const auto& e : m_loaders) {
        if (std::find(e.typeNames.begin(), e.typeNames.end(), typeName) != e.typeNames.end()) {
            return e.loader.get();
        }
    }
    // 종류를 아는 로더가 없으면 바이트 그대로
    for (const auto& e : m_loaders) {
        if (e.loader->resultType() == typeid(BinaryAsset)) {
            return e.loader.get();
        }
    }
    return nullptr;
}

std::shared_ptr<detail::HandleRef> AssetManager::failedHandle(AssetId id, std::type_index type, std::string path, Error error) {
    auto slot = std::make_shared<detail::AssetSlot>();
    slot->id = id;
    slot->type = type;
    slot->virtualPath = std::move(path);
    slot->error = std::move(error);
    slot->state.store(AssetState::Failed, std::memory_order_release);
    std::lock_guard lock(m_mutex);
    ++m_counters.loadsFailed;
    return std::make_shared<detail::HandleRef>(std::move(slot));
}

void AssetManager::enqueueLocked(SlotInfo& info, LoadPriority priority) {
    info.priority = std::max(info.priority, priority);
    m_queue.emplace(std::pair{priorityKey(priority), m_sequence++},
                    std::pair{SlotKey{info.slot->id, info.slot->type}, info.generation});
}

std::shared_ptr<detail::AssetSlot> AssetManager::ensureSlot(AssetId id, std::type_index type, std::string path,
                                                            std::string typeName, const IAssetLoader* loader,
                                                            LoadPriority priority, bool& created) {
    const SlotKey key{id, type};
    auto it = m_slots.find(key);
    created = it == m_slots.end();
    if (created) {
        SlotInfo info;
        info.slot = std::make_shared<detail::AssetSlot>();
        info.slot->id = id;
        info.slot->type = type;
        info.slot->virtualPath = std::move(path);
        info.loader = loader;
        info.typeName = std::move(typeName);
        it = m_slots.emplace(key, std::move(info)).first;
    } else {
        ++m_counters.dedupedRequests;
    }
    SlotInfo& info = it->second;
    info.lastUse = ++m_clock;
    const AssetState st = info.slot->state.load(std::memory_order_acquire);
    if (st == AssetState::Unloaded || st == AssetState::Failed || st == AssetState::Cancelled) {
        ++info.generation;
        info.priority = priority;
        info.dependenciesResolved = false;
        info.slot->state.store(AssetState::Queued, std::memory_order_release);
        enqueueLocked(info, priority);
    } else if (st == AssetState::Queued && priority > info.priority) {
        enqueueLocked(info, priority); // 순서를 올린다 (옛 항목은 꺼낼 때 건너뛴다)
    }
    return info.slot;
}

std::shared_ptr<detail::HandleRef> AssetManager::request(std::string_view path, AssetId id, std::type_index type,
                                                         LoadPriority priority) {
    std::string canonical;
    std::optional<AssetMetadata> meta;
    if (!path.empty()) {
        auto c = m_options.vfs->canonical(path);
        if (!c) {
            return failedHandle(AssetId{}, type, std::string(path), c.error());
        }
        canonical = c->toString();
        if (m_options.registry) {
            meta = m_options.registry->findByPath(canonical);
        }
        id = meta ? meta->id : AssetId::fromPath(canonical);
    } else {
        if (!id.valid()) {
            return failedHandle(id, type, {}, Error{ErrorCode::InvalidArgument, "asset id is nil", {}});
        }
        if (m_options.registry) {
            meta = m_options.registry->find(id);
        }
        if (!meta) {
            return failedHandle(id, type, {}, Error{ErrorCode::NotFound, "asset id is not in the registry", id.toString()});
        }
        canonical = meta->virtualPath;
    }
    std::string typeName =
        meta && !meta->typeName.empty() ? meta->typeName : std::string(typeForExtension(extensionOf(canonical)));
    if (typeName.empty()) {
        typeName = "binary";
    }
    std::unique_lock lock(m_mutex);
    const IAssetLoader* loader = pickLoader(type, typeName);
    if (loader == nullptr) {
        lock.unlock();
        return failedHandle(
            id, type, canonical,
            Error{ErrorCode::Unsupported, "no loader produces the requested type for asset type '" + typeName + "'", canonical});
    }
    const SlotKey key{id, type};
    if (m_options.maxQueuedRequests != 0 && !m_slots.contains(key) && m_queue.size() >= m_options.maxQueuedRequests) {
        lock.unlock();
        return failedHandle(id, type, canonical,
                            Error{ErrorCode::OutOfRange, "load queue reached maxQueuedRequests limit", canonical});
    }
    bool created = false;
    auto slot = ensureSlot(id, type, canonical, typeName, loader, priority, created);
    return std::make_shared<detail::HandleRef>(std::move(slot)); // 잠금 안에서 — purge 와 겨루지 않게
}

bool AssetManager::cancel(AssetId id) {
    std::lock_guard lock(m_mutex);
    bool any = false;
    for (auto& [key, info] : m_slots) {
        if (key.id != id) {
            continue;
        }
        const AssetState st = info.slot->state.load(std::memory_order_acquire);
        if (st != AssetState::Queued && st != AssetState::Loading) {
            continue;
        }
        ++info.generation;
        if (auto req = info.active.lock()) {
            req->cancelled.store(true, std::memory_order_release);
        }
        info.dependencies.clear();
        info.dependenciesResolved = false;
        info.slot->state.store(AssetState::Cancelled, std::memory_order_release);
        m_pendingEvents.push_back({AssetEventKind::Cancelled, id, info.slot->virtualPath, key.type, std::nullopt});
        any = true;
    }
    return any;
}

bool AssetManager::cancelIfUnused(AssetId id) {
    std::lock_guard lock(m_mutex);
    bool any = false;
    for (auto& [key, info] : m_slots) {
        if (key.id != id) {
            continue;
        }
        // 다른 강한 핸들이 공유 참조 중이면 취소하지 않는다
        if (info.slot->strong.load(std::memory_order_acquire) > 1) {
            continue;
        }
        const AssetState st = info.slot->state.load(std::memory_order_acquire);
        if (st != AssetState::Queued && st != AssetState::Loading) {
            continue;
        }
        ++info.generation;
        if (auto req = info.active.lock()) {
            req->cancelled.store(true, std::memory_order_release);
        }
        info.dependencies.clear();
        info.dependenciesResolved = false;
        info.slot->state.store(AssetState::Cancelled, std::memory_order_release);
        m_pendingEvents.push_back({AssetEventKind::Cancelled, id, info.slot->virtualPath, key.type, std::nullopt});
        any = true;
    }
    return any;
}

void AssetManager::pin(AssetId id) {
    std::lock_guard lock(m_mutex);
    for (auto& [key, info] : m_slots) {
        if (key.id == id) {
            info.slot->pinned.store(true, std::memory_order_release);
        }
    }
}

void AssetManager::unpin(AssetId id) {
    std::lock_guard lock(m_mutex);
    for (auto& [key, info] : m_slots) {
        if (key.id == id) {
            info.slot->pinned.store(false, std::memory_order_release);
        }
    }
}

bool AssetManager::dependencyCycle(AssetId start) const {
    if (!m_options.registry) {
        return false;
    }
    // 반복 DFS (깊이 제한) — start 로 돌아오면 순환
    std::set<AssetId> visited;
    std::vector<std::pair<AssetId, u32>> stack{{start, 0}};
    while (!stack.empty()) {
        const auto [id, depth] = stack.back();
        stack.pop_back();
        if (depth > m_options.limits.maxDependencyDepth) {
            return true; // 너무 깊다 — 순환으로 다룬다
        }
        const auto meta = m_options.registry->find(id);
        if (!meta) {
            continue;
        }
        for (const auto& d : meta->dependencies) {
            if (d.kind != DependencyKind::Required) {
                continue;
            }
            if (d.id == start) {
                return true;
            }
            if (visited.insert(d.id).second) {
                stack.emplace_back(d.id, depth + 1);
            }
        }
    }
    return false;
}

void AssetManager::failLocked(SlotInfo& info, Error error, std::vector<AssetEvent>& events) {
    {
        std::lock_guard sl(info.slot->mutex);
        info.slot->error = error;
    }
    info.dependencies.clear();
    info.dependenciesResolved = false;
    info.slot->state.store(AssetState::Failed, std::memory_order_release);
    ++m_counters.loadsFailed;
    events.push_back({AssetEventKind::Failed, info.slot->id, info.slot->virtualPath, info.slot->type, std::move(error)});
}

std::vector<std::shared_ptr<AssetManager::Request>> AssetManager::startLoads(std::vector<AssetEvent>& events) {
    std::vector<std::shared_ptr<Request>> launches;
    std::vector<SlotKey> stillWaiting;
    std::vector<SlotKey> waiting = std::exchange(m_waiting, {});
    usize waitIndex = 0;
    std::set<std::pair<AssetId, std::type_index>> considered;

    while (m_inflight < m_options.maxConcurrentLoads) {
        SlotKey key{AssetId{}, typeid(void)};
        bool fromQueue = false;
        u64 queuedGeneration = 0;
        if (waitIndex < waiting.size()) {
            key = waiting[waitIndex++];
        } else if (!m_queue.empty()) {
            auto top = m_queue.begin();
            // 기아 방지: High/Critical 이 연속 8회 이상 선택되면 가장 오래 대기한 요청 1건을 우선 실행한다
            if (m_highPriorityStreak >= 8 && m_queue.size() > 1) {
                auto oldest = top;
                for (auto qit = std::next(top); qit != m_queue.end(); ++qit) {
                    if (qit->first.second < oldest->first.second) {
                        oldest = qit;
                    }
                }
                top = oldest;
                m_highPriorityStreak = 0;
            } else if (top->first.first <= priorityKey(LoadPriority::High)) {
                ++m_highPriorityStreak;
            } else {
                m_highPriorityStreak = 0;
            }
            key = top->second.first;
            queuedGeneration = top->second.second;
            m_queue.erase(top);
            fromQueue = true;
        } else {
            break;
        }
        auto it = m_slots.find(key);
        if (it == m_slots.end()) {
            continue;
        }
        SlotInfo& info = it->second;
        if (fromQueue && queuedGeneration != info.generation) {
            continue; // 취소된 뒤의 옛 항목
        }
        const AssetState st = info.slot->state.load(std::memory_order_acquire);
        const bool firstLoad = st == AssetState::Queued;
        const bool reload = st == AssetState::Reloading && info.reload && !info.inflight;
        if (!firstLoad && !reload) {
            continue;
        }
        if (!considered.insert({key.id, key.type}).second) {
            continue; // 이번 update 에서 이미 본 슬롯 (대기열의 중복 항목)
        }

        std::optional<AssetMetadata> meta;
        if (m_options.registry) {
            meta = m_options.registry->find(key.id);
        }
        // Required 의존을 먼저
        if (firstLoad && m_options.loadDependencies && meta && !info.dependenciesResolved) {
            std::vector<AssetId> required;
            for (const auto& d : meta->dependencies) {
                if (d.kind == DependencyKind::Required) {
                    required.push_back(d.id);
                }
            }
            if (!required.empty() && info.dependencies.empty() && dependencyCycle(key.id)) {
                failLocked(info, Error{ErrorCode::ValidationFailed, "dependency cycle", info.slot->virtualPath}, events);
                continue;
            }
            bool allReady = true;
            bool failed = false;
            std::string failure;
            std::vector<std::shared_ptr<detail::HandleRef>> refs;
            for (const AssetId dep : required) {
                const auto depMeta = m_options.registry->find(dep);
                if (!depMeta) {
                    failed = true;
                    failure = "missing required dependency " + dep.toString();
                    break;
                }
                const std::string depType = depMeta->typeName.empty() ? std::string("binary") : depMeta->typeName;
                const IAssetLoader* depLoader = defaultLoaderFor(depType);
                if (depLoader == nullptr) {
                    failed = true;
                    failure = "no loader for dependency " + depMeta->virtualPath;
                    break;
                }
                bool created = false;
                auto depSlot = ensureSlot(dep, depLoader->resultType(), depMeta->virtualPath, depType, depLoader,
                                          info.priority, created);
                const AssetState ds = depSlot->state.load(std::memory_order_acquire);
                if (ds == AssetState::Failed) {
                    failed = true;
                    failure = "required dependency failed: " + depMeta->virtualPath;
                    break;
                }
                if (ds != AssetState::Ready && ds != AssetState::Reloading) {
                    allReady = false;
                }
                refs.push_back(std::make_shared<detail::HandleRef>(std::move(depSlot)));
            }
            if (failed) {
                failLocked(info, Error{ErrorCode::NotFound, failure, info.slot->virtualPath}, events);
                continue;
            }
            info.dependencies = std::move(refs); // 기다리는 동안에도 의존을 잡는다
            info.requiredDeps = std::move(required);
            if (!allReady) {
                stillWaiting.push_back(key);
                continue;
            }
            info.dependenciesResolved = true;
        }

        auto req = std::make_shared<Request>();
        req->key = key;
        req->generation = info.generation;
        req->slot = info.slot;
        req->loader = info.loader;
        req->path = info.slot->virtualPath;
        req->typeName = info.typeName;
        req->metadata = std::move(meta);
        req->reload = reload;
        req->priority = info.priority;
        for (const auto& ref : info.dependencies) {
            req->dependencies.emplace_back(ref->slot->id, ref->slot);
        }
        if (firstLoad) {
            info.slot->state.store(AssetState::Loading, std::memory_order_release);
        }
        info.inflight = true;
        info.inflightGeneration = info.generation;
        info.active = req;
        ++m_inflight;
        launches.push_back(std::move(req));
    }
    // 아직 못 본 대기 항목은 다음 update 로
    for (; waitIndex < waiting.size(); ++waitIndex) {
        stillWaiting.push_back(waiting[waitIndex]);
    }
    m_waiting = std::move(stillWaiting);
    return launches;
}

void AssetManager::runLoad(const std::shared_ptr<Request>& req) {
    Completion c{req->key, req->generation, req->reload, makeError(ErrorCode::Cancelled, "load was cancelled", req->path)};
    if (!req->cancelled.load(std::memory_order_acquire)) {
        auto bytes = m_options.vfs->readAll(req->path);
        if (!bytes) {
            c.result = std::unexpected(bytes.error());
        } else if (bytes->size() > m_options.limits.maxFileBytes) {
            c.result = makeError(ErrorCode::OutOfRange, "asset is larger than maxFileBytes", req->path);
        } else if (!req->cancelled.load(std::memory_order_acquire)) {
            LoadContext ctx;
            ctx.id = req->key.id;
            ctx.virtualPath = req->path;
            ctx.typeName = req->typeName;
            ctx.metadata = req->metadata ? &*req->metadata : nullptr;
            ctx.bytes = *bytes;
            ctx.limits = &m_options.limits;
            ctx.m_dependencies = req->dependencies;
            try {
                auto r = req->loader->load(ctx);
                if (r && (!r->object || r->type != req->key.type)) {
                    c.result = makeError(ErrorCode::Unknown,
                                         "loader '" + std::string(req->loader->name()) + "' returned an empty or mistyped object",
                                         req->path);
                } else {
                    c.result = std::move(r);
                }
            } catch (const std::exception& e) {
                c.result = makeError(ErrorCode::Unknown, std::string("loader threw: ") + e.what(), req->path);
            } catch (...) {
                c.result = makeError(ErrorCode::Unknown, "loader threw an unknown exception", req->path);
            }
        }
    }
    std::lock_guard lock(m_completionMutex);
    m_completions.push_back(std::move(c));
    m_completionCv.notify_all();
}

usize AssetManager::scheduleReloadLocked(SlotInfo& info) {
    const AssetState st = info.slot->state.load(std::memory_order_acquire);
    if (st == AssetState::Failed) {
        // 실패한 것은 처음부터 다시
        ++info.generation;
        info.dependenciesResolved = false;
        info.dependencies.clear();
        info.slot->state.store(AssetState::Queued, std::memory_order_release);
        enqueueLocked(info, LoadPriority::High);
        return 1;
    }
    if (st != AssetState::Ready) {
        return 0; // 이미 다시 읽는 중 · 아직 로드 중
    }
    ++info.generation;
    info.reload = true;
    info.slot->state.store(AssetState::Reloading, std::memory_order_release);
    enqueueLocked(info, LoadPriority::High);
    return 1;
}

void AssetManager::applyCompletions(std::vector<Completion>& done, std::vector<AssetEvent>& events) {
    std::vector<AssetId> reloaded;
    for (auto& c : done) {
        --m_inflight;
        auto it = m_slots.find(c.key);
        if (it == m_slots.end()) {
            continue;
        }
        SlotInfo& info = it->second;
        if (info.inflight && info.inflightGeneration == c.generation) {
            info.inflight = false;
        }
        if (c.generation != info.generation) {
            continue; // 취소됐거나 다시 요청됐다
        }
        auto& slot = *info.slot;
        if (c.result) {
            u64 old = 0;
            {
                std::lock_guard sl(slot.mutex);
                old = slot.memoryBytes;
                slot.object = std::move(c.result->object);
                slot.memoryBytes = c.result->memoryBytes;
                slot.error.reset();
            }
            m_memoryBytes = m_memoryBytes - old + slot.memoryBytes;
            slot.version.fetch_add(1, std::memory_order_acq_rel);
            slot.state.store(AssetState::Ready, std::memory_order_release);
            info.reload = false;
            ++m_counters.loadsCompleted;
            if (c.reload) {
                ++m_counters.reloads;
                reloaded.push_back(slot.id);
            }
            events.push_back({c.reload ? AssetEventKind::Reloaded : AssetEventKind::Loaded, slot.id, slot.virtualPath,
                              slot.type, std::nullopt});
        } else if (c.reload) {
            // 옛 객체를 그대로 쓴다
            {
                std::lock_guard sl(slot.mutex);
                slot.error = c.result.error();
            }
            info.reload = false;
            slot.state.store(AssetState::Ready, std::memory_order_release);
            ++m_counters.loadsFailed;
            events.push_back({AssetEventKind::ReloadFailed, slot.id, slot.virtualPath, slot.type, c.result.error()});
        } else {
            failLocked(info, c.result.error(), events);
        }
    }
    // 다시 읽은 에셋을 Required 로 쓰는 로드된 에셋도 다시 읽는다
    if (!reloaded.empty()) {
        for (auto& [key, info] : m_slots) {
            for (const AssetId r : reloaded) {
                if (std::find(info.requiredDeps.begin(), info.requiredDeps.end(), r) != info.requiredDeps.end()) {
                    scheduleReloadLocked(info);
                    break;
                }
            }
        }
    }
}

usize AssetManager::unloadLocked(bool onlyUnreferenced, u64 targetBytes, std::vector<AssetEvent>& events) {
    usize unloaded = 0;
    for (;;) {
        std::vector<std::pair<u64, SlotKey>> candidates;
        for (auto& [key, info] : m_slots) {
            const AssetState st = info.slot->state.load(std::memory_order_acquire);
            if ((st != AssetState::Ready && st != AssetState::Failed) || info.inflight) {
                continue;
            }
            if (onlyUnreferenced && (info.slot->strong.load(std::memory_order_acquire) > 0 ||
                                     info.slot->pinned.load(std::memory_order_acquire))) {
                continue;
            }
            candidates.emplace_back(info.lastUse, key);
        }
        if (candidates.empty()) {
            break;
        }
        std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [use, key] : candidates) {
            if (targetBytes != 0 && m_memoryBytes <= targetBytes) {
                return unloaded;
            }
            auto it = m_slots.find(key);
            auto& slot = *it->second.slot;
            const bool wasReady = slot.state.load(std::memory_order_acquire) == AssetState::Ready;
            {
                std::lock_guard sl(slot.mutex);
                m_memoryBytes -= slot.memoryBytes;
                slot.memoryBytes = 0;
                slot.object.reset();
                slot.error.reset();
            }
            slot.state.store(AssetState::Unloaded, std::memory_order_release);
            if (wasReady) {
                events.push_back({AssetEventKind::Unloaded, slot.id, slot.virtualPath, slot.type, std::nullopt});
                ++unloaded;
            }
            m_slots.erase(it); // 의존 HandleRef 도 풀린다 → 다음 바퀴에서 그 의존이 후보가 될 수 있다
        }
        if (targetBytes != 0 && m_memoryBytes <= targetBytes) {
            break;
        }
    }
    return unloaded;
}

void AssetManager::enforceBudget(std::vector<AssetEvent>& events) {
    if (m_options.memoryBudget == 0 || m_memoryBytes <= m_options.memoryBudget) {
        return;
    }
    m_counters.evictions += unloadLocked(true, m_options.memoryBudget, events);
}

usize AssetManager::purge() {
    std::vector<AssetEvent> events;
    usize n = 0;
    {
        std::lock_guard lock(m_mutex);
        n = unloadLocked(true, 0, events);
    }
    dispatch(events);
    return n;
}

usize AssetManager::reload(AssetId id) {
    std::lock_guard lock(m_mutex);
    usize n = 0;
    for (auto& [key, info] : m_slots) {
        if (key.id == id) {
            n += scheduleReloadLocked(info);
        }
    }
    return n;
}

usize AssetManager::reloadPath(std::string_view virtualPath) {
    auto c = m_options.vfs->canonical(virtualPath);
    if (!c) {
        return 0;
    }
    const std::string path = c->toString();
    std::lock_guard lock(m_mutex);
    usize n = 0;
    for (auto& [key, info] : m_slots) {
        if (info.slot->virtualPath == path) {
            n += scheduleReloadLocked(info);
        }
    }
    return n;
}

void AssetManager::setHotReloadSource(FileWatcher* watcher, std::string mountPoint) {
    m_watcher = watcher;
    if (!mountPoint.empty() && !mountPoint.ends_with("/")) {
        mountPoint += '/';
    }
    m_watchMount = std::move(mountPoint);
}

void AssetManager::processHotReload() {
    if (m_watcher == nullptr) {
        return;
    }
    for (const auto& change : m_watcher->takeChanges()) {
        switch (change.kind) {
        case FileChangeKind::Overflow: {
            std::lock_guard lock(m_mutex);
            for (auto& [key, info] : m_slots) {
                scheduleReloadLocked(info);
            }
            break;
        }
        case FileChangeKind::Added:
        case FileChangeKind::Modified:
        case FileChangeKind::Renamed:
            (void)reloadPath(m_watchMount + change.path);
            break;
        case FileChangeKind::Removed:
            break; // 로드된 객체는 그대로 둔다 (다음 요청이 실패를 알린다)
        }
    }
}

void AssetManager::update() {
    std::vector<AssetEvent> events;
    std::vector<Completion> done;
    {
        std::lock_guard cl(m_completionMutex);
        done.swap(m_completions);
    }
    {
        std::lock_guard lock(m_mutex);
        applyCompletions(done, events);
    }
    processHotReload();
    std::vector<std::shared_ptr<Request>> launches;
    {
        std::lock_guard lock(m_mutex);
        launches = startLoads(events);
    }
    const bool async = m_options.jobs != nullptr && m_options.jobs->workerCount() > 0;
    for (auto& req : launches) {
        if (async) {
            m_options.jobs->submit(*m_group, [this, req] { runLoad(req); }, toAxiontelaPriority(req->priority));
        } else {
            runLoad(req);
        }
    }
    if (!async && !launches.empty()) {
        done.clear();
        {
            std::lock_guard cl(m_completionMutex);
            done.swap(m_completions);
        }
        std::lock_guard lock(m_mutex);
        applyCompletions(done, events);
    }
    {
        std::lock_guard lock(m_mutex);
        enforceBudget(events);
        if (!m_pendingEvents.empty()) {
            events.insert(events.begin(), std::make_move_iterator(m_pendingEvents.begin()),
                          std::make_move_iterator(m_pendingEvents.end()));
            m_pendingEvents.clear();
        }
    }
    dispatch(events);
}

void AssetManager::waitForCompletion(std::chrono::milliseconds timeout) {
    std::unique_lock lock(m_completionMutex);
    m_completionCv.wait_for(lock, timeout, [this] { return !m_completions.empty(); });
}

bool AssetManager::idle() const {
    std::lock_guard lock(m_mutex);
    if (!m_waiting.empty() || m_inflight != 0) {
        return false;
    }
    // 대기열에는 건너뛸 옛 항목만 남았을 수 있다
    for (const auto& [order, entry] : m_queue) {
        const auto it = m_slots.find(entry.first);
        if (it != m_slots.end() && it->second.generation == entry.second) {
            const AssetState st = it->second.slot->state.load(std::memory_order_acquire);
            if (st == AssetState::Queued || st == AssetState::Reloading) {
                return false;
            }
        }
    }
    return true;
}

Result<void> AssetManager::waitIdle(std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        update();
        if (idle()) {
            return {};
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return makeError(ErrorCode::Timeout, "asset manager did not become idle in time");
        }
        waitForCompletion(std::chrono::milliseconds(5));
    }
}

AssetSubscription AssetManager::subscribe(AssetEventCallback callback) {
    const AssetSubscription id = m_nextSubscription++;
    m_subscribers.emplace_back(id, std::move(callback));
    return id;
}

void AssetManager::unsubscribe(AssetSubscription id) {
    std::erase_if(m_subscribers, [id](const auto& s) { return s.first == id; });
}

void AssetManager::dispatch(std::vector<AssetEvent>& events) {
    if (events.empty()) {
        return;
    }
    const auto subscribers = m_subscribers; // 콜백 안에서 구독을 바꿔도 안전하게
    for (const auto& e : events) {
        for (const auto& [id, cb] : subscribers) {
            cb(e);
        }
    }
    events.clear();
}

LoadingProgress AssetManager::progress() const {
    const auto s = stats();
    LoadingProgress p;
    p.ready = s.ready;
    p.pending = s.queued + s.loading;
    p.failed = s.failed;
    p.total = p.ready + p.pending + p.failed;
    return p;
}

AssetManagerStats AssetManager::stats() const {
    std::lock_guard lock(m_mutex);
    AssetManagerStats s = m_counters;
    s.slots = m_slots.size();
    s.memoryBytes = m_memoryBytes;
    for (const auto& [key, info] : m_slots) {
        switch (info.slot->state.load(std::memory_order_acquire)) {
        case AssetState::Ready:
        case AssetState::Reloading:
            ++s.ready;
            break;
        case AssetState::Queued:
            ++s.queued;
            break;
        case AssetState::Loading:
            ++s.loading;
            break;
        case AssetState::Failed:
            ++s.failed;
            break;
        case AssetState::Unloaded:
        case AssetState::Cancelled:
            break;
        }
    }
    return s;
}

AssetState AssetManager::state(AssetId id) const {
    std::lock_guard lock(m_mutex);
    AssetState best = AssetState::Unloaded;
    for (const auto& [key, info] : m_slots) {
        if (key.id == id) {
            best = std::max(best, info.slot->state.load(std::memory_order_acquire));
        }
    }
    return best;
}

} // namespace thesoryta
