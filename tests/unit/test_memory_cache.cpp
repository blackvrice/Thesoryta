#include <doctest/doctest.h>

#include <thread>

#include <thesoryta/cache/CacheKey.hpp>
#include <thesoryta/cache/MemoryCache.hpp>

using namespace thesoryta;

namespace {
std::shared_ptr<const std::string> val(std::string s) {
    return std::make_shared<const std::string>(std::move(s));
}
} // namespace

TEST_CASE("memory cache: hit, miss, LRU eviction within budget") {
    MemoryCache c({.budgetBytes = 30});
    c.put<std::string>("a", val("A"), 10);
    c.put<std::string>("b", val("B"), 10);
    c.put<std::string>("c", val("C"), 10);
    CHECK(*c.get<std::string>("a") == "A"); // a 가 최근이 된다
    c.put<std::string>("d", val("D"), 10);  // b 가 가장 오래됨 → 쫓겨남
    CHECK(c.contains("a"));
    CHECK_FALSE(c.contains("b"));
    CHECK(c.contains("c"));
    CHECK(c.get<std::string>("zzz") == nullptr);
    const auto s = c.stats();
    CHECK(s.hits == 1);
    CHECK(s.misses == 1);
    CHECK(s.evictions == 1);
    CHECK(s.bytes == 30);
}

TEST_CASE("memory cache: pinned and externally referenced entries survive") {
    MemoryCache c({.budgetBytes = 20});
    c.put<std::string>("pinned", val("P"), 10);
    REQUIRE(c.pin("pinned"));
    auto held = val("H");
    c.put<std::string>("held", held, 10); // 밖에서 쥐고 있다
    c.put<std::string>("x", val("X"), 10);
    CHECK(c.contains("pinned"));
    CHECK(c.contains("held"));
    CHECK_FALSE(c.contains("x")); // 쫓아낼 수 있는 것은 x 하나
    c.put<std::string>("y", val("Y"), 10);
    CHECK(c.overBudget() == false);
    held.reset();
    c.put<std::string>("z", val("Z"), 10);
    CHECK_FALSE(c.contains("held"));
    CHECK(c.unpin("pinned"));
    CHECK_FALSE(c.unpin("pinned"));
}

TEST_CASE("memory cache: over budget when nothing can be evicted") {
    MemoryCache c({.budgetBytes = 10});
    c.put<std::string>("a", val("A"), 10);
    REQUIRE(c.pin("a"));
    auto b = val("B"); // 넣기 전부터 쥐고 있다
    c.put<std::string>("b", b, 10);
    c.put<std::string>("c", val("C"), 10);
    CHECK(c.contains("a"));
    CHECK(c.contains("b"));
    CHECK_FALSE(c.contains("c"));
    CHECK(c.overBudget());
}

TEST_CASE("memory cache: LFU keeps frequently used entries") {
    MemoryCache c({.budgetBytes = 30, .policy = EvictionPolicy::Lfu});
    c.put<std::string>("hot", val("1"), 10);
    c.put<std::string>("warm", val("2"), 10);
    c.put<std::string>("cold", val("3"), 10);
    for (int i = 0; i < 5; ++i) {
        (void)c.get<std::string>("hot");
    }
    (void)c.get<std::string>("warm");
    (void)c.get<std::string>("cold");
    (void)c.get<std::string>("cold");
    c.put<std::string>("new", val("4"), 10);
    CHECK(c.contains("hot"));
    CHECK(c.contains("cold"));
    CHECK_FALSE(c.contains("warm"));
}

TEST_CASE("memory cache: TTL expiry, replace, budget changes and callbacks") {
    MemoryCache c({.budgetBytes = 100, .ttl = std::chrono::milliseconds(20)});
    std::vector<std::string> evicted;
    c.setEvictCallback([&](std::string_view k, u64) { evicted.emplace_back(k); });
    c.put<std::string>("t", val("T"), 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(c.get<std::string>("t") == nullptr);
    CHECK(c.stats().expirations == 1);
    CHECK(evicted == std::vector<std::string>{"t"});
    c.put<std::string>("r", val("1"), 10);
    c.put<std::string>("r", val("2"), 20);
    CHECK(*c.get<std::string>("r") == "2");
    CHECK(c.stats().bytes == 20);
    c.setBudget(5);
    CHECK_FALSE(c.contains("r"));
    CHECK(c.budget() == 5);
}

TEST_CASE("memory cache: concurrent puts and gets keep accounting consistent") {
    MemoryCache c({.budgetBytes = 1000});
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t) {
        ts.emplace_back([&, t] {
            for (int i = 0; i < 2000; ++i) {
                const std::string k = std::to_string((i * 7 + t) % 300);
                c.put<std::string>(k, val(k), 10);
                (void)c.get<std::string>(std::to_string(i % 300));
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    const auto s = c.stats();
    CHECK(s.bytes <= 1000);
    CHECK(s.bytes == s.entries * 10);
}

TEST_CASE("cache key: every input changes the key; dependency order does not") {
    const auto h1 = ContentHash::of(std::string_view("src"));
    const auto d1 = ContentHash::of(std::string_view("d1"));
    const auto d2 = ContentHash::of(std::string_view("d2"));
    auto base = [&] {
        return CacheKeyBuilder("texture.bc7").source(h1).settings("{}").importer("image", 1).processor("bc7", 1).platform(
            "windows-x64").format("bc7");
    };
    const auto k = base().build();
    CHECK(k == base().build());
    CHECK(k != base().settings("{\"srgb\":1}").build());
    CHECK(k != base().platform("linux-x64").build());
    CHECK(k != CacheKeyBuilder("texture.bc7").source(h1).settings("{}").importer("image", 2).processor("bc7", 1).platform(
                    "windows-x64").format("bc7").build());
    CHECK(base().dependency(d1).dependency(d2).build() == base().dependency(d2).dependency(d1).build());
    CHECK(base().dependency(d1).build() != k);
    CHECK(CacheKeyBuilder("a").field("x", "yz").build() != CacheKeyBuilder("a").field("xy", "z").build());
}

TEST_CASE("memory cache: invalidateByPrefix and hitRate") {
    MemoryCache cache({.budgetBytes = 1024});
    cache.put("pak1:a", std::make_shared<const int>(1), 100);
    cache.put("pak1:b", std::make_shared<const int>(2), 100);
    cache.put("pak2:c", std::make_shared<const int>(3), 100);
    CHECK(cache.get<int>("pak1:a") != nullptr);
    CHECK(cache.get<int>("missing") == nullptr);
    CHECK(cache.stats().hitRate() == doctest::Approx(0.5));
    CHECK(cache.invalidateByPrefix("pak1:") == 2);
    CHECK_FALSE(cache.contains("pak1:a"));
    CHECK_FALSE(cache.contains("pak1:b"));
    CHECK(cache.contains("pak2:c"));
}
