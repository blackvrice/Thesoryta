#pragma once
// 에셋 관리자 (Manager) — 요청 · 중복 제거 · 우선순위 비동기 로딩 · 의존 순서 · 핸들 · 메모리 예산 · 이벤트 · Hot Reload.
//
//   auto vfs = std::make_shared<thesoryta::VirtualFileSystem>();
//   vfs->mount("assets://", *thesoryta::LocalFileProvider::create("./assets"));
//   axiontela::JobSystem jobs(4);
//   auto mgr = thesoryta::AssetManager::create({.vfs = vfs, .jobs = &jobs});
//
//   auto cfg = (*mgr)->load<thesoryta::TextAsset>("assets://config/game.json");   // 즉시 돌아온다 (Queued)
//   (*mgr)->update();                                   // 매 프레임 (소유자 스레드): 로딩 시작 · 완료 반영 · 이벤트
//   if (cfg.ready()) use(cfg.get()->text);
//
// 상태: Unloaded → Queued → Loading → Ready | Failed. Ready → Reloading → Ready (실패하면 옛 객체 유지).
// 같은 (id, 타입) 은 한 슬롯 — 몇 번을 요청해도 한 번만 읽는다. 우선순위가 높은 요청이 오면 대기 중 순서를 올린다.
// 동시 로딩 수 ≤ maxConcurrentLoads. Required 의존 (레지스트리 메타데이터) 을 먼저 로드한다 — 순환이면 Failed.
//
// 핸들: AssetHandle<T> (강한) 가 하나라도 살아 있으면 purge · 예산 정리가 그 에셋을 내리지 않는다. WeakAssetHandle 은 잡지 않는다.
// get() 은 shared_ptr — 다른 스레드가 쓰는 중에 Hot Reload 로 바뀌어도 이미 받은 객체는 살아 있다.
//
// 스레드 안전: load · loadPath · cancel · pin · unpin · stats 는 아무 스레드에서 불러도 된다. update · waitIdle · purge ·
// reload 와 이벤트 콜백은 소유자 스레드 하나에서 (이벤트는 update 안에서만 나간다 — 게임 루프에서 안전하게 처리).
// 핸들의 읽기 (state · get · version) 는 아무 스레드에서.

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include <thesoryta/core/Ids.hpp>
#include <thesoryta/core/Limits.hpp>
#include <thesoryta/manager/AssetLoader.hpp>

namespace axiontela::inline AXIONTELA_ABI_NAMESPACE {
class JobSystem;
class JobGroup;
}

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

class VirtualFileSystem;
class AssetRegistry;
class FileWatcher;

enum class AssetState : u8 { Unloaded, Queued, Loading, Ready, Failed, Reloading, Cancelled };
[[nodiscard]] std::string_view assetStateName(AssetState s) noexcept;

enum class LoadPriority : u8 { Background = 0, Low = 1, Normal = 2, High = 3, Critical = 4 };

namespace detail {

struct AssetSlot {
    AssetId id;
    std::type_index type = typeid(void);
    std::string virtualPath;
    std::atomic<AssetState> state{AssetState::Unloaded};
    std::atomic<u32> strong{0};
    std::atomic<u64> version{0}; // Ready 가 될 때마다 (처음 로드 = 1, Hot Reload 마다 +1)
    std::atomic<bool> pinned{false};

    mutable std::mutex mutex;
    std::shared_ptr<const void> object;
    std::optional<Error> error;
    u64 memoryBytes = 0;
};

// 강한 참조 하나 — 사라지면 슬롯의 strong 을 내린다
struct HandleRef {
    explicit HandleRef(std::shared_ptr<AssetSlot> s) noexcept : slot(std::move(s)) { slot->strong.fetch_add(1, std::memory_order_relaxed); }
    ~HandleRef() { slot->strong.fetch_sub(1, std::memory_order_acq_rel); }
    HandleRef(const HandleRef&) = delete;
    HandleRef& operator=(const HandleRef&) = delete;
    std::shared_ptr<AssetSlot> slot;
};

} // namespace detail

template <class T>
class WeakAssetHandle;

template <class T>
class AssetHandle {
public:
    AssetHandle() = default;
    explicit AssetHandle(std::shared_ptr<detail::HandleRef> ref) noexcept : m_ref(std::move(ref)) {}

    [[nodiscard]] bool valid() const noexcept { return m_ref != nullptr; }
    explicit operator bool() const noexcept { return valid(); }
    [[nodiscard]] AssetId id() const noexcept { return m_ref ? m_ref->slot->id : AssetId{}; }
    [[nodiscard]] const std::string& path() const noexcept {
        static const std::string empty;
        return m_ref ? m_ref->slot->virtualPath : empty;
    }
    [[nodiscard]] AssetState state() const noexcept {
        return m_ref ? m_ref->slot->state.load(std::memory_order_acquire) : AssetState::Unloaded;
    }
    // Ready 이거나 Reloading (옛 객체를 쓸 수 있다)
    [[nodiscard]] bool ready() const noexcept {
        const AssetState s = state();
        return s == AssetState::Ready || s == AssetState::Reloading;
    }
    [[nodiscard]] bool failed() const noexcept { return state() == AssetState::Failed; }
    [[nodiscard]] bool cancelled() const noexcept { return state() == AssetState::Cancelled; }
    [[nodiscard]] bool pending() const noexcept {
        const AssetState s = state();
        return s == AssetState::Queued || s == AssetState::Loading;
    }
    [[nodiscard]] u64 version() const noexcept { return m_ref ? m_ref->slot->version.load(std::memory_order_acquire) : 0; }
    // 마지막 실패 (로드 실패 또는 Hot Reload 실패)
    [[nodiscard]] std::optional<Error> error() const {
        if (!m_ref) {
            return std::nullopt;
        }
        std::lock_guard lock(m_ref->slot->mutex);
        return m_ref->slot->error;
    }
    [[nodiscard]] std::shared_ptr<const T> get() const {
        return m_ref ? std::static_pointer_cast<const T>(detail::slotObject(*m_ref->slot, typeid(T))) : nullptr;
    }
    [[nodiscard]] WeakAssetHandle<T> weak() const noexcept;

    friend bool operator==(const AssetHandle& a, const AssetHandle& b) noexcept {
        return (a.m_ref ? a.m_ref->slot.get() : nullptr) == (b.m_ref ? b.m_ref->slot.get() : nullptr);
    }

private:
    std::shared_ptr<detail::HandleRef> m_ref;
};

template <class T>
class WeakAssetHandle {
public:
    WeakAssetHandle() = default;
    explicit WeakAssetHandle(std::weak_ptr<detail::AssetSlot> slot) noexcept : m_slot(std::move(slot)) {}

    [[nodiscard]] bool expired() const noexcept {
        auto s = m_slot.lock();
        if (!s) {
            return true;
        }
        const AssetState st = s->state.load(std::memory_order_acquire);
        return st == AssetState::Unloaded || st == AssetState::Cancelled;
    }
    // 아직 로드되어 있으면 강한 핸들
    [[nodiscard]] AssetHandle<T> lock() const {
        auto s = m_slot.lock();
        if (!s) {
            return {};
        }
        const AssetState st = s->state.load(std::memory_order_acquire);
        if (st != AssetState::Ready && st != AssetState::Reloading) {
            return {};
        }
        return AssetHandle<T>(std::make_shared<detail::HandleRef>(std::move(s)));
    }

private:
    std::weak_ptr<detail::AssetSlot> m_slot;
};

template <class T>
WeakAssetHandle<T> AssetHandle<T>::weak() const noexcept {
    return m_ref ? WeakAssetHandle<T>(m_ref->slot) : WeakAssetHandle<T>{};
}

enum class AssetEventKind : u8 { Loaded, Failed, Reloaded, ReloadFailed, Unloaded, Cancelled };
[[nodiscard]] std::string_view assetEventKindName(AssetEventKind k) noexcept;

struct AssetEvent {
    AssetEventKind kind = AssetEventKind::Loaded;
    AssetId id;
    std::string path;
    std::type_index type = typeid(void);
    std::optional<Error> error;
};

struct AssetManagerOptions {
    std::shared_ptr<VirtualFileSystem> vfs;     // 필수
    std::shared_ptr<AssetRegistry> registry{};    // 선택: id ↔ 경로 · 종류 · 의존
    axiontela::JobSystem* jobs = nullptr;       // 없으면 update() 안에서 차례로 읽는다
    u32 maxConcurrentLoads = 8;                 // limits.maxConcurrentLoads 이하
    u32 maxQueuedRequests = 65536;              // 대기 큐 상한 (0 = 무제한)
    u64 memoryBudget = 0;                       // 0 = 제한 없음. 넘으면 잡지 않은 에셋을 오래 안 쓴 순서로 내린다
    bool loadDependencies = true;
    bool registerDefaultLoaders = true;         // BinaryLoader · TextLoader
    SecurityLimits limits{};
};

struct LoadingProgress {
    usize total = 0;
    usize ready = 0;
    usize pending = 0;
    usize failed = 0;

    [[nodiscard]] f32 ratio() const noexcept {
        return total == 0 ? 1.0f : static_cast<f32>(ready + failed) / static_cast<f32>(total);
    }
};

struct AssetManagerStats {
    usize slots = 0;
    usize ready = 0;
    usize queued = 0;
    usize loading = 0;
    usize failed = 0;
    u64 memoryBytes = 0;
    u64 loadsCompleted = 0;
    u64 loadsFailed = 0;
    u64 dedupedRequests = 0; // 이미 있는 슬롯으로 돌아간 요청
    u64 reloads = 0;
    u64 evictions = 0;
};

using AssetEventCallback = std::function<void(const AssetEvent&)>;
using AssetSubscription = u64;

class AssetManager {
public:
    [[nodiscard]] static Result<std::unique_ptr<AssetManager>> create(AssetManagerOptions options);
    ~AssetManager(); // 대기 중 요청을 취소하고 진행 중인 로드가 끝나기를 기다린다
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    Result<void> addLoader(std::shared_ptr<const IAssetLoader> loader);

    // 요청 (비동기). 경로가 잘못되면 Failed 상태의 핸들 (error() 에 이유)
    template <class T>
    [[nodiscard]] AssetHandle<T> load(std::string_view virtualPath, LoadPriority priority = LoadPriority::Normal) {
        return AssetHandle<T>(request(virtualPath, AssetId{}, typeid(T), priority));
    }
    template <class T>
    [[nodiscard]] AssetHandle<T> load(AssetId id, LoadPriority priority = LoadPriority::Normal) {
        return AssetHandle<T>(request({}, id, typeid(T), priority));
    }
    // 요청하고 끝날 때까지 update 를 돌린다 (소유자 스레드)
    template <class T>
    [[nodiscard]] Result<AssetHandle<T>> loadNow(std::string_view virtualPath) {
        auto h = load<T>(virtualPath, LoadPriority::Critical);
        return finishNow(h);
    }
    template <class T>
    [[nodiscard]] Result<AssetHandle<T>> loadNow(AssetId id) {
        auto h = load<T>(id, LoadPriority::Critical);
        return finishNow(h);
    }

    // 일괄 비동기 요청
    template <class T>
    [[nodiscard]] std::vector<AssetHandle<T>> loadBatch(std::span<const std::string_view> virtualPaths,
                                                        LoadPriority priority = LoadPriority::Normal) {
        std::vector<AssetHandle<T>> out;
        out.reserve(virtualPaths.size());
        for (const std::string_view p : virtualPaths) {
            out.push_back(load<T>(p, priority));
        }
        return out;
    }

    // 대기 중이면 취소 (진행 중이면 결과를 버린다). 취소했으면 true
    bool cancel(AssetId id);
    // 다른 강한 핸들이 공유 참조 중(strong > 1)이면 취소하지 않는 안전 취소
    bool cancelIfUnused(AssetId id);
    void pin(AssetId id);
    void unpin(AssetId id);

    // 소유자 스레드: 완료 반영 · 새 로드 시작 · Hot Reload 변경 처리 · 예산 정리 · 이벤트 전달
    void update();
    // 대기 · 진행 중인 것이 없을 때까지 update (timeout 이 지나면 Timeout)
    Result<void> waitIdle(std::chrono::milliseconds timeout = std::chrono::milliseconds(60'000));
    [[nodiscard]] bool idle() const;
    [[nodiscard]] LoadingProgress progress() const;

    // 다시 읽는다 (Ready 인 슬롯 — 모든 타입). 다시 읽기를 시작한 슬롯 수
    usize reload(AssetId id);
    usize reloadPath(std::string_view virtualPath);
    // 강한 핸들 · pin 이 없는 Ready/Failed 슬롯을 내린다. 내린 수
    usize purge();

    // Hot Reload: watcher (소유자가 수명 관리) 의 변경을 update 에서 받아 mountPoint + 상대 경로를 다시 읽는다.
    // Overflow 면 로드된 모든 에셋을 다시 읽는다. nullptr 이면 끈다
    void setHotReloadSource(FileWatcher* watcher, std::string mountPoint);

    AssetSubscription subscribe(AssetEventCallback callback);
    void unsubscribe(AssetSubscription id);

    [[nodiscard]] AssetManagerStats stats() const;
    [[nodiscard]] AssetState state(AssetId id) const; // 아무 타입이든 가장 앞선 상태

    explicit AssetManager(AssetManagerOptions options);

private:
    struct Request;
    struct Completion;
    struct LoaderEntry {
        std::shared_ptr<const IAssetLoader> loader;
        std::vector<std::string> typeNames;
    };
    struct SlotInfo {
        std::shared_ptr<detail::AssetSlot> slot;
        const IAssetLoader* loader = nullptr;
        std::string typeName;
        std::vector<std::shared_ptr<detail::HandleRef>> dependencies; // Required 의존을 잡는다
        std::vector<AssetId> requiredDeps;                             // 레지스트리 메타데이터의 Required 의존
        std::weak_ptr<Request> active;                                 // 진행 중인 로드 (취소 신호)
        u64 inflightGeneration = 0;
        bool inflight = false;
        bool dependenciesResolved = false;
        u64 lastUse = 0;
        u64 generation = 0; // 취소 · 다시 요청을 구분한다
        LoadPriority priority = LoadPriority::Normal;
        bool reload = false;
    };
    struct SlotKey {
        AssetId id;
        std::type_index type;
        friend bool operator==(const SlotKey&, const SlotKey&) = default;
    };
    struct SlotKeyHash {
        std::size_t operator()(const SlotKey& k) const noexcept {
            return std::hash<AssetId>{}(k.id) ^ (k.type.hash_code() * 0x9E3779B97F4A7C15ull);
        }
    };

    std::shared_ptr<detail::HandleRef> request(std::string_view path, AssetId id, std::type_index type, LoadPriority priority);
    template <class T>
    Result<AssetHandle<T>> finishNow(AssetHandle<T> h) {
        while (h.pending()) {
            update();
            if (h.pending()) {
                waitForCompletion(std::chrono::milliseconds(5));
            }
        }
        if (h.failed()) {
            return std::unexpected(h.error().value_or(Error{ErrorCode::Unknown, "load failed", {}}));
        }
        return h;
    }
    void waitForCompletion(std::chrono::milliseconds timeout);
    const IAssetLoader* pickLoader(std::type_index type, std::string_view typeName) const;
    const IAssetLoader* defaultLoaderFor(std::string_view typeName) const;
    std::shared_ptr<detail::AssetSlot> ensureSlot(AssetId id, std::type_index type, std::string path, std::string typeName,
                                                  const IAssetLoader* loader, LoadPriority priority, bool& created);
    void enqueueLocked(SlotInfo& info, LoadPriority priority);
    void failLocked(SlotInfo& info, Error error, std::vector<AssetEvent>& events);
    std::vector<std::shared_ptr<Request>> startLoads(std::vector<AssetEvent>& events);
    void applyCompletions(std::vector<Completion>& done, std::vector<AssetEvent>& events);
    void processHotReload();
    void enforceBudget(std::vector<AssetEvent>& events);
    usize unloadLocked(bool onlyUnreferenced, u64 targetBytes, std::vector<AssetEvent>& events);
    usize scheduleReloadLocked(SlotInfo& info);
    bool dependencyCycle(AssetId start) const;
    void runLoad(const std::shared_ptr<Request>& req);
    std::shared_ptr<detail::HandleRef> failedHandle(AssetId id, std::type_index type, std::string path, Error error);
    void dispatch(std::vector<AssetEvent>& events);

    AssetManagerOptions m_options;
    std::vector<LoaderEntry> m_loaders;

    mutable std::mutex m_mutex; // 슬롯 · 대기열
    std::unordered_map<SlotKey, SlotInfo, SlotKeyHash> m_slots;
    std::multimap<std::pair<int, u64>, std::pair<SlotKey, u64>> m_queue; // (-우선순위, 순번) → (슬롯, generation)
    std::vector<SlotKey> m_waiting;                                       // 의존 대기
    u64 m_sequence = 0;
    u64 m_clock = 0;
    u32 m_inflight = 0;
    u32 m_highPriorityStreak = 0; // 기아 방지 카운터
    u64 m_memoryBytes = 0;
    AssetManagerStats m_counters;

    std::mutex m_completionMutex;
    std::condition_variable m_completionCv;
    std::vector<Completion> m_completions;
    std::unique_ptr<axiontela::JobGroup> m_group; // Worker 로드 (소멸자가 기다린다)

    std::vector<std::pair<AssetSubscription, AssetEventCallback>> m_subscribers;
    AssetSubscription m_nextSubscription = 1;
    std::vector<AssetEvent> m_pendingEvents; // 다른 스레드의 cancel 이 만든 이벤트

    FileWatcher* m_watcher = nullptr;
    std::string m_watchMount;
};

} // namespace thesoryta
