#include <doctest/doctest.h>

#include <atomic>
#include <stdexcept>
#include <thread>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/manager/AssetManager.hpp>
#include <thesoryta/registry/AssetRegistry.hpp>
#include <thesoryta/vfs/MemoryFileProvider.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>

using namespace thesoryta;
using namespace std::chrono_literals;

namespace {

struct Fixture {
    std::shared_ptr<VirtualFileSystem> vfs = std::make_shared<VirtualFileSystem>();
    std::shared_ptr<MemoryFileProvider> mem = std::make_shared<MemoryFileProvider>();
    Fixture() { REQUIRE(vfs->mount("assets://", mem)); }
    void put(std::string_view path, std::string_view text) { REQUIRE(mem->add(path, text)); }
};

struct Material {
    std::string name;
    std::shared_ptr<const TextAsset> texture;
};

// "material" 종류: 첫 줄 = 이름, Required 의존 (텍스처 텍스트) 을 받는다
class MaterialLoader final : public IAssetLoader {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "material"; }
    [[nodiscard]] std::type_index resultType() const noexcept override { return typeid(Material); }
    [[nodiscard]] std::vector<std::string> typeNames() const override { return {"material"}; }
    [[nodiscard]] Result<LoadResult> load(const LoadContext& ctx) const override {
        auto m = std::make_shared<Material>();
        m->name.assign(reinterpret_cast<const char*>(ctx.bytes.data()), ctx.bytes.size());
        if (ctx.metadata != nullptr && !ctx.metadata->dependencies.empty()) {
            m->texture = ctx.dependency<TextAsset>(ctx.metadata->dependencies[0].id);
            if (!m->texture) {
                return makeError(ErrorCode::NotFound, "texture dependency is not loaded");
            }
        }
        return makeLoadResult<Material>(std::move(m), 64);
    }
};

// 동시 실행 수 · 순서를 기록하는 로더
struct Probe {
    std::atomic<int> active{0};
    std::atomic<int> peak{0};
    std::mutex mutex;
    std::vector<std::string> order;
};

struct Probed {
    std::string path;
};

class ProbeLoader final : public IAssetLoader {
public:
    explicit ProbeLoader(Probe& p, std::chrono::milliseconds delay = 0ms) : m_probe(p), m_delay(delay) {}
    [[nodiscard]] std::string_view name() const noexcept override { return "probe"; }
    [[nodiscard]] std::type_index resultType() const noexcept override { return typeid(Probed); }
    [[nodiscard]] std::vector<std::string> typeNames() const override { return {"*"}; }
    [[nodiscard]] Result<LoadResult> load(const LoadContext& ctx) const override {
        const int now = m_probe.active.fetch_add(1) + 1;
        int peak = m_probe.peak.load();
        while (now > peak && !m_probe.peak.compare_exchange_weak(peak, now)) {
        }
        {
            std::lock_guard lock(m_probe.mutex);
            m_probe.order.emplace_back(ctx.virtualPath);
        }
        std::this_thread::sleep_for(m_delay);
        m_probe.active.fetch_sub(1);
        if (std::string_view(reinterpret_cast<const char*>(ctx.bytes.data()), ctx.bytes.size()) == "throw") {
            throw std::runtime_error("boom");
        }
        return makeLoadResult<Probed>(std::make_shared<Probed>(Probed{std::string(ctx.virtualPath)}), 10);
    }

private:
    Probe& m_probe;
    std::chrono::milliseconds m_delay;
};

AssetMetadata meta(std::string_view path, std::string_view type) {
    AssetMetadata m;
    m.id = AssetId::generate();
    m.virtualPath = std::string(path);
    m.typeName = std::string(type);
    return m;
}

} // namespace

TEST_CASE("manager: create validates options") {
    CHECK(AssetManager::create({}).error().code == ErrorCode::InvalidArgument);
    Fixture f;
    CHECK(AssetManager::create({.vfs = f.vfs, .maxConcurrentLoads = 0}).error().code == ErrorCode::InvalidArgument);
    auto m = AssetManager::create({.vfs = f.vfs});
    REQUIRE(m);
    CHECK((*m)->addLoader(std::make_shared<TextLoader>()).error().code == ErrorCode::AlreadyExists);
}

TEST_CASE("manager: load text, dedup, separate slots per type") {
    Fixture f;
    f.put("config/game.json", "\xEF\xBB\xBF{\"speed\":3}");
    auto m = AssetManager::create({.vfs = f.vfs});
    REQUIRE(m);
    auto& mgr = **m;
    auto a = mgr.load<TextAsset>("assets://config/game.json");
    auto b = mgr.load<TextAsset>("assets://config/../config/game.json");
    CHECK(a == b);
    CHECK(a.state() == AssetState::Queued);
    CHECK(a.get() == nullptr);
    REQUIRE(mgr.waitIdle());
    REQUIRE(a.ready());
    CHECK(a.get()->text == "{\"speed\":3}"); // BOM 제거
    CHECK(a.version() == 1);
    CHECK(a.id() == AssetId::fromPath("assets://config/game.json"));
    auto bin = mgr.load<BinaryAsset>("assets://config/game.json");
    CHECK(!(bin == AssetHandle<BinaryAsset>{}));
    REQUIRE(mgr.waitIdle());
    CHECK(bin.get()->bytes.size() == 14);
    const auto s = mgr.stats();
    CHECK(s.slots == 2);
    CHECK(s.ready == 2);
    CHECK(s.dedupedRequests == 1);
    CHECK(s.loadsCompleted == 2);
    CHECK(s.memoryBytes > 0);
}

TEST_CASE("manager: failures are reported on the handle and as events") {
    Fixture f;
    f.put("bad.txt", "\xff\xfe");
    auto m = AssetManager::create({.vfs = f.vfs});
    REQUIRE(m);
    std::vector<AssetEvent> events;
    (*m)->subscribe([&](const AssetEvent& e) { events.push_back(e); });
    auto missing = (*m)->load<TextAsset>("assets://nope.txt");
    auto invalid = (*m)->load<TextAsset>("assets://../escape");
    auto badUtf8 = (*m)->load<TextAsset>("assets://bad.txt");
    CHECK(invalid.failed()); // 즉시
    REQUIRE((*m)->waitIdle());
    CHECK(missing.failed());
    CHECK(missing.error()->code == ErrorCode::NotFound);
    CHECK(badUtf8.failed());
    CHECK(badUtf8.error()->code == ErrorCode::ParseError);
    CHECK(events.size() == 2);
    for (const auto& e : events) {
        CHECK(e.kind == AssetEventKind::Failed);
    }
    // 다시 요청하면 다시 시도한다
    f.put("nope.txt", "now here");
    auto again = (*m)->load<TextAsset>("assets://nope.txt");
    REQUIRE((*m)->waitIdle());
    CHECK(again.ready());
    CHECK(missing.ready()); // 같은 슬롯
}

TEST_CASE("manager: loader exceptions and wrong types become failures") {
    Fixture f;
    f.put("x.dat", "throw");
    Probe probe;
    auto m = AssetManager::create({.vfs = f.vfs});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<ProbeLoader>(probe)));
    auto h = (*m)->loadNow<Probed>("assets://x.dat");
    REQUIRE(!h);
    CHECK(h.error().message.find("boom") != std::string::npos);
    struct Nothing {};
    auto none = (*m)->load<Nothing>("assets://x.dat");
    CHECK(none.failed());
    CHECK(none.error()->code == ErrorCode::Unsupported);
}

TEST_CASE("manager: async loading respects maxConcurrentLoads") {
    Fixture f;
    for (int i = 0; i < 40; ++i) {
        f.put("f" + std::to_string(i), "x");
    }
    axiontela::JobSystem jobs(6);
    Probe probe;
    auto m = AssetManager::create({.vfs = f.vfs, .jobs = &jobs, .maxConcurrentLoads = 3});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<ProbeLoader>(probe, 2ms)));
    std::vector<AssetHandle<Probed>> hs;
    for (int i = 0; i < 40; ++i) {
        hs.push_back((*m)->load<Probed>("assets://f" + std::to_string(i)));
    }
    REQUIRE((*m)->waitIdle());
    for (const auto& h : hs) {
        REQUIRE(h.ready());
        CHECK(h.get()->path == h.path());
    }
    CHECK(probe.peak.load() <= 3);
    CHECK(probe.peak.load() >= 2);
}

TEST_CASE("manager: higher priority loads first") {
    Fixture f;
    f.put("low", "1");
    f.put("normal", "2");
    f.put("critical", "3");
    Probe probe;
    auto m = AssetManager::create({.vfs = f.vfs, .maxConcurrentLoads = 1});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<ProbeLoader>(probe)));
    auto a = (*m)->load<Probed>("assets://low", LoadPriority::Low);
    auto b = (*m)->load<Probed>("assets://normal");
    auto c = (*m)->load<Probed>("assets://critical", LoadPriority::Critical);
    auto a2 = (*m)->load<Probed>("assets://low", LoadPriority::High); // 순서를 올린다
    REQUIRE((*m)->waitIdle());
    CHECK(probe.order == std::vector<std::string>{"assets://critical", "assets://low", "assets://normal"});
}

TEST_CASE("manager: cancel a queued load") {
    Fixture f;
    f.put("a", "1");
    Probe probe;
    auto m = AssetManager::create({.vfs = f.vfs});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<ProbeLoader>(probe)));
    std::vector<AssetEventKind> kinds;
    (*m)->subscribe([&](const AssetEvent& e) { kinds.push_back(e.kind); });
    auto h = (*m)->load<Probed>("assets://a");
    CHECK((*m)->cancel(h.id()));
    CHECK(!(*m)->cancel(h.id()));
    REQUIRE((*m)->waitIdle());
    CHECK(h.state() == AssetState::Cancelled);
    CHECK(h.cancelled());
    CHECK(probe.order.empty());
    CHECK(kinds == std::vector<AssetEventKind>{AssetEventKind::Cancelled});
}

TEST_CASE("manager: cancel while loading discards the result") {
    Fixture f;
    f.put("slow", "1");
    axiontela::JobSystem jobs(1);
    Probe probe;
    auto m = AssetManager::create({.vfs = f.vfs, .jobs = &jobs});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<ProbeLoader>(probe, 50ms)));
    auto h = (*m)->load<Probed>("assets://slow");
    (*m)->update(); // 시작
    CHECK(h.state() == AssetState::Loading);
    CHECK((*m)->cancel(h.id()));
    REQUIRE((*m)->waitIdle());
    CHECK(h.state() == AssetState::Cancelled);
    CHECK(h.get() == nullptr);
}

TEST_CASE("manager: required dependencies load first and stay alive") {
    Fixture f;
    f.put("tex/stone.txt", "STONE");
    f.put("mat/wall.mat", "wall");
    auto reg = std::make_shared<AssetRegistry>();
    auto tex = meta("assets://tex/stone.txt", "text");
    auto mat = meta("assets://mat/wall.mat", "material");
    mat.dependencies.push_back({tex.id, DependencyKind::Required, {}});
    REQUIRE(reg->add(tex));
    REQUIRE(reg->add(mat));
    auto m = AssetManager::create({.vfs = f.vfs, .registry = reg});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<MaterialLoader>()));
    std::vector<std::string> loaded;
    (*m)->subscribe([&](const AssetEvent& e) {
        if (e.kind == AssetEventKind::Loaded) {
            loaded.push_back(e.path);
        }
    });
    auto h = (*m)->loadNow<Material>(mat.id);
    REQUIRE(h);
    CHECK(h->get()->name == "wall");
    REQUIRE(h->get()->texture);
    CHECK(h->get()->texture->text == "STONE");
    CHECK(loaded == std::vector<std::string>{"assets://tex/stone.txt", "assets://mat/wall.mat"});
    // 텍스처를 아무도 잡지 않았지만 재질이 잡고 있다 → purge 가 내리지 않는다
    CHECK((*m)->purge() == 0);
    CHECK((*m)->state(tex.id) == AssetState::Ready);
    // 재질을 놓으면 둘 다 내려간다
    *h = {};
    CHECK((*m)->purge() == 2);
    CHECK((*m)->stats().slots == 0);
}

TEST_CASE("manager: missing and cyclic dependencies fail") {
    Fixture f;
    f.put("a.mat", "a");
    f.put("b.mat", "b");
    f.put("c.mat", "c");
    auto reg = std::make_shared<AssetRegistry>();
    auto a = meta("assets://a.mat", "material");
    auto b = meta("assets://b.mat", "material");
    auto c = meta("assets://c.mat", "material");
    a.dependencies.push_back({b.id, DependencyKind::Required, {}});
    b.dependencies.push_back({a.id, DependencyKind::Required, {}});
    c.dependencies.push_back({AssetId::generate(), DependencyKind::Required, {}});
    REQUIRE(reg->add(a));
    REQUIRE(reg->add(b));
    REQUIRE(reg->add(c));
    auto m = AssetManager::create({.vfs = f.vfs, .registry = reg});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<MaterialLoader>()));
    auto ha = (*m)->load<Material>(a.id);
    auto hc = (*m)->load<Material>(c.id);
    REQUIRE((*m)->waitIdle(5s));
    CHECK(ha.failed());
    CHECK(ha.error()->message.find("cycle") != std::string::npos);
    CHECK(hc.failed());
    CHECK(hc.error()->message.find("missing") != std::string::npos);
    CHECK((*m)->load<Material>(AssetId::generate()).failed());
}

TEST_CASE("manager: purge, pin, weak handles") {
    Fixture f;
    f.put("a.txt", "a");
    f.put("b.txt", "b");
    auto m = AssetManager::create({.vfs = f.vfs});
    REQUIRE(m);
    auto a = (*m)->load<TextAsset>("assets://a.txt");
    auto b = (*m)->load<TextAsset>("assets://b.txt");
    REQUIRE((*m)->waitIdle());
    auto weakA = a.weak();
    auto weakB = b.weak();
    CHECK(weakA.lock().get()->text == "a");
    (*m)->pin(b.id());
    const auto keep = a.get(); // 객체는 핸들과 따로 살아 있을 수 있다
    a = {};
    b = {};
    CHECK((*m)->purge() == 1);
    CHECK(weakA.expired());
    CHECK(!weakA.lock());
    CHECK(keep->text == "a");
    CHECK(!weakB.expired());
    (*m)->unpin(weakB.lock().id());
    CHECK((*m)->purge() == 1);
    CHECK(weakB.expired());
}

TEST_CASE("manager: memory budget evicts least recently used unreferenced assets") {
    Fixture f;
    for (int i = 0; i < 6; ++i) {
        f.put("f" + std::to_string(i), std::string(1000, 'x'));
    }
    auto m = AssetManager::create({.vfs = f.vfs, .memoryBudget = 3500});
    REQUIRE(m);
    auto held = (*m)->load<BinaryAsset>("assets://f0");
    for (int i = 1; i < 6; ++i) {
        (void)(*m)->load<BinaryAsset>("assets://f" + std::to_string(i));
    }
    REQUIRE((*m)->waitIdle());
    const auto s = (*m)->stats();
    CHECK(s.memoryBytes <= 3500);
    CHECK(s.evictions >= 2);
    CHECK(held.ready()); // 잡은 것은 남는다
}

TEST_CASE("manager: reload swaps the object, failure keeps the old one") {
    Fixture f;
    f.put("dialog.txt", "hello");
    auto m = AssetManager::create({.vfs = f.vfs});
    REQUIRE(m);
    std::vector<AssetEventKind> kinds;
    (*m)->subscribe([&](const AssetEvent& e) { kinds.push_back(e.kind); });
    auto h = (*m)->loadNow<TextAsset>("assets://dialog.txt");
    REQUIRE(h);
    const auto before = h->get();
    f.put("dialog.txt", "hello, world");
    CHECK((*m)->reload(h->id()) == 1);
    CHECK(h->state() == AssetState::Reloading);
    CHECK(h->get() == before); // 다시 읽는 동안 옛 객체
    REQUIRE((*m)->waitIdle());
    CHECK(h->get()->text == "hello, world");
    CHECK(before->text == "hello"); // 이미 받은 객체는 그대로
    CHECK(h->version() == 2);

    f.put("dialog.txt", "\xC0\x80"); // 잘못된 UTF-8
    CHECK((*m)->reloadPath("assets://dialog.txt") == 1);
    REQUIRE((*m)->waitIdle());
    CHECK(h->ready());
    CHECK(h->get()->text == "hello, world");
    CHECK(h->version() == 2);
    CHECK(h->error().has_value());
    CHECK(kinds == std::vector<AssetEventKind>{AssetEventKind::Loaded, AssetEventKind::Reloaded, AssetEventKind::ReloadFailed});
}

TEST_CASE("manager: reloading a dependency reloads its dependents") {
    Fixture f;
    f.put("t.txt", "v1");
    f.put("m.mat", "mat");
    auto reg = std::make_shared<AssetRegistry>();
    auto tex = meta("assets://t.txt", "text");
    auto mat = meta("assets://m.mat", "material");
    mat.dependencies.push_back({tex.id, DependencyKind::Required, {}});
    REQUIRE(reg->add(tex));
    REQUIRE(reg->add(mat));
    auto m = AssetManager::create({.vfs = f.vfs, .registry = reg});
    REQUIRE(m);
    REQUIRE((*m)->addLoader(std::make_shared<MaterialLoader>()));
    auto h = (*m)->loadNow<Material>(mat.id);
    REQUIRE(h);
    f.put("t.txt", "v2");
    CHECK((*m)->reload(tex.id) == 1);
    REQUIRE((*m)->waitIdle());
    CHECK(h->version() == 2);
    CHECK(h->get()->texture->text == "v2");
}

TEST_CASE("manager: concurrent requests from many threads") {
    Fixture f;
    for (int i = 0; i < 20; ++i) {
        f.put("c" + std::to_string(i), "x");
    }
    axiontela::JobSystem jobs(4);
    auto m = AssetManager::create({.vfs = f.vfs, .jobs = &jobs});
    REQUIRE(m);
    std::vector<std::thread> threads;
    std::atomic<int> ok{0};
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 20; ++i) {
                auto h = (*m)->load<TextAsset>("assets://c" + std::to_string((i + t) % 20));
                ok += h.valid() ? 1 : 0;
            }
        });
    }
    for (int i = 0; i < 50; ++i) {
        (*m)->update();
        std::this_thread::sleep_for(1ms);
    }
    for (auto& t : threads) {
        t.join();
    }
    REQUIRE((*m)->waitIdle());
    CHECK(ok.load() == 80);
    const auto s = (*m)->stats();
    CHECK(s.slots == 20);
    CHECK(s.loadsCompleted == 20);
    CHECK(s.dedupedRequests == 60);
}

TEST_CASE("manager: v0.2 batch load, cancelIfUnused, progress, queue limit, and Background priority") {
    Fixture f;
    for (int i = 0; i < 4; ++i) {
        f.put("b" + std::to_string(i), "val-" + std::to_string(i));
    }
    auto m = AssetManager::create({.vfs = f.vfs, .maxQueuedRequests = 3});
    REQUIRE(m);
    const std::string_view paths[] = {"assets://b0", "assets://b1", "assets://b2"};
    auto handles = (*m)->loadBatch<TextAsset>(paths, LoadPriority::Background);
    REQUIRE(handles.size() == 3);
    // 큐 상한 (3) 초과 시 4번째 요청은 실패 핸들
    auto overflow = (*m)->load<TextAsset>("assets://b3");
    CHECK(overflow.failed());

    // 공유 핸들이 2개일 때 cancelIfUnused 는 취소하지 않는다
    auto sharedCopy = (*m)->load<TextAsset>("assets://b0");
    CHECK_FALSE((*m)->cancelIfUnused(handles[0].id()));
    sharedCopy = {};
    // strong == 1 이면 취소 가능
    CHECK((*m)->cancelIfUnused(handles[0].id()));
    CHECK(handles[0].cancelled());

    REQUIRE((*m)->waitIdle());
    const auto p = (*m)->progress();
    CHECK(p.ready == 2);
    CHECK(p.pending == 0);
    CHECK(p.ratio() == doctest::Approx(1.0f));
}
