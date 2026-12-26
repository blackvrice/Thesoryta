// Thesoryta 벤치마크 — 실제 측정 (모의 값 없음). 결과 해석: docs/BENCHMARKS.md.
//
//   thesoryta_bench            전체 (수십 초)
//   thesoryta_bench --quick    작게 (CI 연기 시험 — 숫자는 참고용이 아니다)
//   thesoryta_bench --json f   결과를 JSON 으로도
//
// 각 항목은 같은 일을 여러 번 하고 중앙값 (median) 을 쓴다. 디스크 항목은 OS 파일 캐시가 데워진 상태를 잰다
// (차가운 캐시는 운영체제 · 장치마다 너무 달라 이 도구가 재지 않는다).

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/asset.hpp>

namespace fs = std::filesystem;
using namespace thesoryta;
using Clock = std::chrono::steady_clock;

namespace {

struct Row {
    std::string name;
    double value = 0;
    std::string unit;
    std::string note;
};

std::vector<Row> g_rows;
bool g_quick = false;

double medianSeconds(int runs, const std::function<void()>& fn) {
    std::vector<double> t;
    for (int i = 0; i < runs; ++i) {
        const auto a = Clock::now();
        fn();
        t.push_back(std::chrono::duration<double>(Clock::now() - a).count());
    }
    std::sort(t.begin(), t.end());
    return t[t.size() / 2];
}

void report(std::string name, double value, std::string unit, std::string note = {}) {
    std::printf("%-46s %14.2f %-10s %s\n", name.c_str(), value, unit.c_str(), note.c_str());
    std::fflush(stdout);
    g_rows.push_back({std::move(name), value, std::move(unit), std::move(note)});
}

std::vector<u8> randomBytes(usize n, u32 seed) {
    std::vector<u8> v(n);
    std::mt19937 rng(seed);
    for (usize i = 0; i + 4 <= n; i += 4) {
        const u32 x = rng();
        std::memcpy(&v[i], &x, 4);
    }
    return v;
}

void writeFile(const fs::path& p, const std::vector<u8>& b) {
    fs::create_directories(p.parent_path());
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

void benchCore() {
    const usize mb = g_quick ? 4 : 64;
    const auto data = randomBytes(mb << 20, 1);
    const double s = medianSeconds(g_quick ? 1 : 5, [&] { (void)ContentHash::of(data); });
    report("ContentHash (SHA-256)", static_cast<double>(mb) / s, "MiB/s", std::to_string(mb) + " MiB buffer");

    const int n = g_quick ? 20'000 : 200'000;
    std::vector<std::string> paths;
    for (int i = 0; i < n; ++i) {
        paths.push_back("assets://textures\\characters/../characters/hero_" + std::to_string(i) + ".png");
    }
    const double ps = medianSeconds(3, [&] {
        for (const auto& p : paths) {
            (void)VirtualPath::parse(p);
        }
    });
    report("VirtualPath::parse (normalizing)", static_cast<double>(n) / ps / 1e6, "M paths/s");

    const double ids = medianSeconds(3, [&] {
        for (const auto& p : paths) {
            (void)AssetId::fromPath(p);
        }
    });
    report("AssetId::fromPath", static_cast<double>(n) / ids / 1e6, "M ids/s");
}

void benchRegistry() {
    const int n = g_quick ? 20'000 : 200'000;
    std::vector<AssetMetadata> metas(static_cast<usize>(n));
    for (int i = 0; i < n; ++i) {
        auto& m = metas[static_cast<usize>(i)];
        m.id = AssetId::fromPath("assets://a/" + std::to_string(i));
        m.virtualPath = "assets://a/" + std::to_string(i);
        m.typeName = i % 3 == 0 ? "texture" : "audio";
        m.tags = {i % 2 == 0 ? "even" : "odd"};
    }
    AssetRegistry reg;
    const auto a = Clock::now();
    (void)reg.addBatch(metas);
    const double add = std::chrono::duration<double>(Clock::now() - a).count();
    report("AssetRegistry::addBatch", static_cast<double>(n) / add / 1e3, "K assets/s", std::to_string(n) + " assets");
    const double find = medianSeconds(3, [&] {
        for (int i = 0; i < n; ++i) {
            (void)reg.idForPath(metas[static_cast<usize>(i)].virtualPath);
        }
    });
    report("AssetRegistry::idForPath", static_cast<double>(n) / find / 1e6, "M lookups/s");
    const double q = medianSeconds(3, [&] { (void)reg.query({.type = AssetTypeId::of("texture"), .tags = {"even"}}); });
    report("AssetRegistry::query (type + tag)", q * 1e3, "ms", std::to_string(n) + " assets");
    const double qp = medianSeconds(5, [&] { (void)reg.findByPrefix("assets://a/100"); });
    report("AssetRegistry::findByPrefix", qp * 1e6, "us", "indexed prefix lookup");
}

void benchPackage(const fs::path& work) {
    const int files = g_quick ? 64 : 512;
    const usize each = g_quick ? 64 * 1024 : 512 * 1024;
    const fs::path src = work / "src";
    u64 total = 0;
    for (int i = 0; i < files; ++i) {
        // 절반은 무작위 (압축 불가), 절반은 반복 (중복 청크 다수)
        auto bytes = i % 2 == 0 ? randomBytes(each, static_cast<u32>(i)) : std::vector<u8>(each, static_cast<u8>(i % 7));
        writeFile(src / ("d" + std::to_string(i % 8)) / ("f" + std::to_string(i) + ".bin"), bytes);
        total += each;
    }
    const double totalMiB = static_cast<double>(total) / (1 << 20);
    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    std::vector<u32> workerList;
    if (g_quick) {
        workerList = {0u, std::min(hw - 1, 8u)};
    } else {
        for (const u32 w : {0u, 1u, 2u, 4u, 8u, 16u}) {
            if (w == 0 || w <= hw) {
                workerList.push_back(w);
            }
        }
    }
    for (const u32 workers : workerList) {
        axiontela::JobSystem jobs(workers);
        const double s = medianSeconds(g_quick ? 1 : 3, [&] {
            PackageBuilder b;
            (void)b.addDirectory(src);
            auto r = b.build({.output = work / "bench.tpack", .jobs = &jobs});
            if (!r) {
                std::fprintf(stderr, "build failed: %s\n", r.error().message.c_str());
                std::exit(1);
            }
        });
        report("PackageBuilder::build (" + std::to_string(workers) + " workers)", totalMiB / s, "MiB/s",
               std::to_string(files) + " files, " + std::to_string(static_cast<int>(totalMiB)) + " MiB");
    }
    auto pack = PackageReader::open(work / "bench.tpack");
    if (!pack) {
        std::exit(1);
    }
    const double openS = medianSeconds(5, [&] { (void)PackageReader::open(work / "bench.tpack"); });
    report("PackageReader::open (header + TOC)", openS * 1e3, "ms", std::to_string((*pack)->entries().size()) + " entries");
    const double readS = medianSeconds(g_quick ? 1 : 3, [&] {
        for (const auto& e : (*pack)->entries()) {
            (void)(*pack)->read(e);
        }
    });
    report("PackageReader::read (all, SHA-256 checked)", totalMiB / readS, "MiB/s", "warm OS cache");
    std::mt19937 rng(7);
    const int reads = g_quick ? 2000 : 20000;
    std::vector<u8> dst(4096);
    const double rr = medianSeconds(3, [&] {
        for (int i = 0; i < reads; ++i) {
            const auto& e = (*pack)->entries()[rng() % (*pack)->entries().size()];
            (void)(*pack)->readRange(e, rng() % (e.size - dst.size()), dst);
        }
    });
    report("PackageReader::readRange 4 KiB random", static_cast<double>(reads) / rr / 1e3, "K reads/s",
           "each read checks its 256 KiB chunk");
    const double seq = medianSeconds(g_quick ? 1 : 3, [&] {
        for (const auto& e : (*pack)->entries()) {
            for (u64 off = 0; off < e.size; off += dst.size()) {
                (void)(*pack)->readRange(e, off, dst);
            }
        }
    });
    report("PackageReader::readRange 4 KiB sequential", totalMiB / seq, "MiB/s",
           "all entries; each chunk decoded once (verified-chunk cache)");
    axiontela::JobSystem jobs(std::min(hw - 1, 8u));
    const double vs = medianSeconds(g_quick ? 1 : 3, [&] { (void)(*pack)->verify(&jobs); });
    report("PackageReader::verify (parallel)", totalMiB / vs, "MiB/s");
}

void benchCache(const fs::path& work) {
    MemoryCache cache({.budgetBytes = 1ull << 30});
    const int n = g_quick ? 20'000 : 200'000;
    std::vector<std::string> keys;
    for (int i = 0; i < n; ++i) {
        keys.push_back("asset:" + std::to_string(i));
    }
    auto value = std::make_shared<const int>(1);
    const double put = medianSeconds(1, [&] {
        for (const auto& k : keys) {
            cache.put<int>(k, value, 64);
        }
    });
    report("MemoryCache::put", static_cast<double>(n) / put / 1e6, "M ops/s");
    const double get = medianSeconds(3, [&] {
        for (const auto& k : keys) {
            (void)cache.get<int>(k);
        }
    });
    report("MemoryCache::get (hit)", static_cast<double>(n) / get / 1e6, "M ops/s");

    auto disk = DiskCache::open(work / "cache");
    if (!disk) {
        return;
    }
    const auto blob = randomBytes(256 * 1024, 3);
    const int m = g_quick ? 20 : 200;
    std::vector<ContentHash> dk;
    for (int i = 0; i < m; ++i) {
        dk.push_back(ContentHash::of("k" + std::to_string(i)));
    }
    const double dp = medianSeconds(1, [&] {
        for (const auto& k : dk) {
            (void)(*disk)->put(k, blob);
        }
    });
    report("DiskCache::put 256 KiB (atomic)", static_cast<double>(m) * 0.25 / dp, "MiB/s");
    const double dg = medianSeconds(3, [&] {
        for (const auto& k : dk) {
            (void)(*disk)->get(k);
        }
    });
    report("DiskCache::get 256 KiB (verified)", static_cast<double>(m) * 0.25 / dg, "MiB/s", "warm OS cache");
}

void benchManager() {
    const int n = g_quick ? 2'000 : 20'000;
    auto vfs = std::make_shared<VirtualFileSystem>();
    auto mem = std::make_shared<MemoryFileProvider>();
    for (int i = 0; i < n; ++i) {
        (void)mem->add("t/" + std::to_string(i) + ".txt", std::string_view("small text asset"));
    }
    (void)vfs->mount("assets://", mem);
    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    axiontela::JobSystem jobs(std::min(hw - 1, 8u));
    auto m = AssetManager::create({.vfs = vfs, .jobs = &jobs, .maxConcurrentLoads = 32});
    if (!m) {
        return;
    }
    std::vector<AssetHandle<TextAsset>> hs;
    hs.reserve(static_cast<usize>(n));
    const auto a = Clock::now();
    for (int i = 0; i < n; ++i) {
        hs.push_back((*m)->load<TextAsset>("assets://t/" + std::to_string(i) + ".txt"));
    }
    const double req = std::chrono::duration<double>(Clock::now() - a).count();
    (void)(*m)->waitIdle();
    const double all = std::chrono::duration<double>(Clock::now() - a).count();
    report("AssetManager::load request", static_cast<double>(n) / req / 1e3, "K req/s");
    report("AssetManager small assets end-to-end", static_cast<double>(n) / all / 1e3, "K assets/s",
           std::to_string(n) + " in-memory files");
    const auto b = Clock::now();
    for (int i = 0; i < n; ++i) {
        (void)(*m)->load<TextAsset>("assets://t/" + std::to_string(i) + ".txt");
    }
    const double dedup = std::chrono::duration<double>(Clock::now() - b).count();
    report("AssetManager::load (already loaded)", static_cast<double>(n) / dedup / 1e3, "K req/s");
}

void benchWatcher(const fs::path& work) {
    const int n = g_quick ? 1'000 : 10'000;
    for (int i = 0; i < n; ++i) {
        writeFile(work / "watch" / std::to_string(i % 32) / (std::to_string(i) + ".txt"), {1});
    }
    auto w = FileWatcher::create(work / "watch");
    if (!w) {
        return;
    }
    const double s = medianSeconds(5, [&] { (void)(*w)->poll(); });
    report("FileWatcher::poll (no changes)", s * 1e3, "ms", std::to_string(n) + " files");
}

} // namespace

int main(int argc, char** argv) {
    std::string jsonOut;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--quick") == 0) {
            g_quick = true;
        } else if (std::strcmp(argv[i], "--json") == 0 && i + 1 < argc) {
            jsonOut = argv[++i];
        }
    }
    const fs::path work = fs::temp_directory_path() / ("thesoryta-bench-" + AssetId::generate().toString().substr(0, 8));
    fs::create_directories(work);
#ifdef NDEBUG
    const char* build = "release";
#else
    const char* build = "debug (numbers are not representative)";
#endif
    std::printf("Thesoryta %s benchmarks — %s build, %u hardware threads%s\n\n", THESORYTA_VERSION_STRING, build,
                std::thread::hardware_concurrency(), g_quick ? ", quick mode" : "");
    benchCore();
    benchRegistry();
    benchPackage(work);
    benchCache(work);
    benchManager();
    benchWatcher(work);
    std::error_code ec;
    fs::remove_all(work, ec);
    if (!jsonOut.empty()) {
        std::ofstream o(jsonOut);
        o << "{\"version\":\"" << THESORYTA_VERSION_STRING << "\",\"build\":\"" << build << "\",\"threads\":"
          << std::thread::hardware_concurrency() << ",\"results\":[";
        for (usize i = 0; i < g_rows.size(); ++i) {
            o << (i ? "," : "") << "{\"name\":\"" << g_rows[i].name << "\",\"value\":" << g_rows[i].value << ",\"unit\":\""
              << g_rows[i].unit << "\"}";
        }
        o << "]}\n";
    }
    return 0;
}
