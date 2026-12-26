// 동시성 스트레스 — 같은 객체를 여러 스레드가 동시에 쓴다 (TSan 프리셋에서 경합 검출)
#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <thread>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/asset.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::TempDir;

namespace {

std::vector<u8> pattern(usize n, u32 seed) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>((i * 131 + seed * 17) ^ (i >> 7));
    }
    return v;
}

} // namespace

TEST_CASE("stress: concurrent package reads through the VFS") {
    TempDir dir;
    PackageBuilder b;
    for (u32 i = 0; i < 32; ++i) {
        REQUIRE(b.addBytes("f" + std::to_string(i), pattern(5000 + i * 37, i)));
    }
    REQUIRE(b.build({.output = dir / "p.tpack", .chunkBytes = 1024}));
    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("pak://", std::make_shared<PackageFileProvider>(*pack)));
    std::atomic<int> errors{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int k = 0; k < 200; ++k) {
                const u32 i = static_cast<u32>((t * 7 + k) % 32);
                auto f = vfs.open("pak://f" + std::to_string(i));
                if (!f) {
                    ++errors;
                    continue;
                }
                const u64 off = static_cast<u64>(k * 97) % (*f)->size();
                std::vector<u8> dst(700);
                auto n = (*f)->readAt(off, dst);
                const auto expect = pattern(5000 + i * 37, i);
                if (!n || !std::equal(dst.begin(), dst.begin() + static_cast<std::ptrdiff_t>(*n),
                                      expect.begin() + static_cast<std::ptrdiff_t>(off))) {
                    ++errors;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    CHECK(errors.load() == 0);
}

TEST_CASE("stress: registry writers and readers") {
    AssetRegistry reg;
    std::atomic<bool> stop{false};
    std::atomic<int> errors{0};
    std::vector<std::thread> threads;
    for (int w = 0; w < 4; ++w) {
        threads.emplace_back([&, w] {
            for (int i = 0; i < 500; ++i) {
                AssetMetadata m;
                m.id = AssetId::generate();
                m.virtualPath = "assets://w" + std::to_string(w) + "/a" + std::to_string(i);
                m.typeName = "text";
                if (!reg.add(m)) {
                    ++errors;
                }
                if (i % 5 == 0 && !reg.remove(m.id)) {
                    ++errors;
                }
            }
        });
    }
    for (int r = 0; r < 3; ++r) {
        threads.emplace_back([&] {
            while (!stop.load()) {
                (void)reg.size();
                (void)reg.findByPath("assets://w0/a1");
                (void)reg.query({});
            }
        });
    }
    for (int i = 0; i < 4; ++i) {
        threads[static_cast<usize>(i)].join();
    }
    stop = true;
    for (usize i = 4; i < threads.size(); ++i) {
        threads[i].join();
    }
    CHECK(errors.load() == 0);
    CHECK(reg.size() == 4 * 400);
}

TEST_CASE("stress: memory cache under contention") {
    MemoryCache cache({.budgetBytes = 64 * 1024});
    std::vector<std::thread> threads;
    std::atomic<int> wrong{0};
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 2000; ++i) {
                const std::string key = "k" + std::to_string(i % 97);
                if (i % 3 == 0) {
                    cache.put<std::string>(key, std::make_shared<const std::string>(std::to_string(i % 97)), 512);
                } else if (auto v = cache.get<std::string>(key)) {
                    if (*v != std::to_string(i % 97)) {
                        ++wrong;
                    }
                }
                if (t == 0 && i % 100 == 0) {
                    (void)cache.trim();
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    CHECK(wrong.load() == 0);
    (void)cache.trim(); // 읽는 쪽이 잡고 있던 항목은 그때 건너뛰었을 수 있다
    CHECK(cache.stats().bytes <= 64 * 1024);
}

TEST_CASE("stress: asset manager with many requesters, reloads and purges") {
    auto vfs = std::make_shared<VirtualFileSystem>();
    auto mem = std::make_shared<MemoryFileProvider>();
    for (int i = 0; i < 64; ++i) {
        REQUIRE(mem->add("s" + std::to_string(i), std::to_string(i)));
    }
    REQUIRE(vfs->mount("assets://", mem));
    axiontela::JobSystem jobs(4);
    auto m = AssetManager::create({.vfs = vfs, .jobs = &jobs, .maxConcurrentLoads = 6});
    REQUIRE(m);
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            std::vector<AssetHandle<TextAsset>> held;
            for (int i = 0; !stop.load(); ++i) {
                const int k = (i * 13 + t) % 64;
                auto h = (*m)->load<TextAsset>("assets://s" + std::to_string(k));
                if (auto v = h.get(); v && v->text != std::to_string(k)) {
                    ++wrong;
                }
                if (i % 4 == 0) {
                    held.push_back(std::move(h));
                }
                if (held.size() > 16) {
                    held.erase(held.begin());
                }
            }
        });
    }
    for (int frame = 0; frame < 300; ++frame) {
        (*m)->update();
        if (frame % 50 == 25) {
            (void)(*m)->purge();
        }
        if (frame % 40 == 10) {
            (void)(*m)->reloadPath("assets://s3");
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    stop = true;
    for (auto& t : threads) {
        t.join();
    }
    REQUIRE((*m)->waitIdle());
    CHECK(wrong.load() == 0);
    CHECK((*m)->stats().loading == 0);
}
