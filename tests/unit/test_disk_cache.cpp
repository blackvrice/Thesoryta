#include <doctest/doctest.h>

#include <atomic>
#include <fstream>
#include <thread>

#include <thesoryta/cache/DiskCache.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::bytesOf;
using thesoryta::test::TempDir;

TEST_CASE("disk cache: put/get round-trip and miss") {
    TempDir dir;
    auto c = DiskCache::open(dir / "cache");
    REQUIRE(c);
    const auto key = ContentHash::of(std::string_view("k"));
    CHECK_FALSE((*c)->get(key).value().has_value());
    REQUIRE((*c)->put(key, bytesOf("derived data")));
    auto hit = (*c)->get(key);
    REQUIRE(hit);
    REQUIRE(hit->has_value());
    CHECK(thesoryta::test::textOf(**hit) == "derived data");
    CHECK((*c)->contains(key));
    CHECK((*c)->stats().value().entries == 1);
    REQUIRE((*c)->remove(key));
    CHECK_FALSE((*c)->contains(key));
}

TEST_CASE("disk cache: corrupted or truncated entries are discarded, never returned") {
    TempDir dir;
    auto c = DiskCache::open(dir / "cache");
    REQUIRE(c);
    const auto key = ContentHash::of(std::string_view("k"));
    REQUIRE((*c)->put(key, bytesOf("0123456789")));
    const std::string hex = key.toString();
    const auto file = dir / ("cache/" + hex.substr(0, 2) + "/" + hex + ".tcache");
    REQUIRE(std::filesystem::exists(file));
    {
        std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(-1, std::ios::end);
        f.put('X');
    }
    CHECK_FALSE((*c)->get(key).value().has_value());
    CHECK_FALSE(std::filesystem::exists(file));
    REQUIRE((*c)->put(key, bytesOf("0123456789")));
    std::filesystem::resize_file(file, 30); // 반쯤 쓴 파일 흉내
    CHECK_FALSE((*c)->get(key).value().has_value());
}

TEST_CASE("disk cache: verifyAll and size-bounded cleanup") {
    TempDir dir;
    auto c = DiskCache::open(dir / "cache");
    REQUIRE(c);
    for (int i = 0; i < 10; ++i) {
        REQUIRE((*c)->put(ContentHash::of(std::to_string(i)), std::vector<u8>(100, static_cast<u8>(i))));
    }
    dir.write("cache/zz/garbage.tcache", "not an entry");
    CHECK((*c)->verifyAll().value() == 1);
    const auto before = (*c)->stats().value();
    CHECK(before.entries == 10);
    const u64 removed = (*c)->cleanup(before.bytes / 2).value();
    CHECK(removed > 0);
    CHECK((*c)->stats().value().bytes <= before.bytes / 2);
}

TEST_CASE("disk cache: concurrent writers of the same key leave a valid entry") {
    TempDir dir;
    auto c = DiskCache::open(dir / "cache");
    REQUIRE(c);
    const auto key = ContentHash::of(std::string_view("shared"));
    const std::vector<u8> payload(64 * 1024, 7);
    std::vector<std::thread> ts;
    std::atomic<int> refusals{0};
    std::atomic<int> mismatches{0};
    for (int t = 0; t < 4; ++t) {
        ts.emplace_back([&] {
            for (int i = 0; i < 20; ++i) {
                if (!(*c)->put(key, payload)) {
                    // Windows: 다른 스레드가 이름을 바꾸는 중이면 잠깐 거절될 수 있다 — 값은 같으므로 무해
                    ++refusals;
                }
                auto g = (*c)->get(key);
                if (g && g->has_value() && **g != payload) {
                    ++mismatches;
                }
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    auto final = (*c)->get(key);
    REQUIRE(final);
    REQUIRE(final->has_value());
    CHECK(**final == payload);
    CHECK(mismatches.load() == 0);
    MESSAGE("transient put refusals: " << refusals.load());
}
