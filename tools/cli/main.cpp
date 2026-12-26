// thesoryta — Thesoryta 명령줄 도구.
//
//   thesoryta scan <dir> [--root assets://] [--assign-ids] [--json]
//   thesoryta pack <dir> -o <out.tpack> [--name N] [--version V] [--kind base|patch|dlc] [--chunk-kib K] [--jobs N] [--json]
//   thesoryta unpack <pack> -o <dir>
//   thesoryta inspect <pack> [--json]
//   thesoryta verify <pack> [--jobs N] [--json]
//   thesoryta duplicates <dir> [--json]
//   thesoryta diff <base.tpack> <next.tpack> [--json]
//   thesoryta cache <stats|verify|cleanup> <dir> [--max-mib M] [--json]
//   thesoryta version
//
// 종료 코드: 0 = 성공 · 문제 없음, 1 = 작업 실패 또는 문제를 찾음 (검증 실패 · 중복 · 훑기 오류), 2 = 사용법 오류.
// --json: 표준 출력에 JSON 하나 (기계용). 진단은 표준 오류로.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/asset.hpp>

using namespace thesoryta;

namespace {

constexpr int kOk = 0;
constexpr int kFound = 1;
constexpr int kUsage = 2;

struct Args {
    std::vector<std::string> positional;
    std::map<std::string, std::string, std::less<>> options;
    std::vector<std::string> flags;

    [[nodiscard]] bool flag(std::string_view f) const {
        return std::find(flags.begin(), flags.end(), f) != flags.end();
    }
    [[nodiscard]] std::optional<std::string> option(std::string_view o) const {
        const auto it = options.find(o);
        return it == options.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
};

// 값을 받는 옵션
bool takesValue(std::string_view o) {
    return o == "-o" || o == "--output" || o == "--root" || o == "--name" || o == "--version" || o == "--kind" ||
           o == "--chunk-kib" || o == "--jobs" || o == "--workers" || o == "--max-mib" || o == "--compression" ||
           o == "--compression-level" || o == "--memory-budget" || o == "--type" || o == "--tag" || o == "--prefix";
}

std::optional<Args> parseArgs(int argc, char** argv, int from) {
    Args a;
    for (int i = from; i < argc; ++i) {
        std::string s = argv[i];
        if (s.starts_with("-") && s.size() > 1) {
            if (takesValue(s)) {
                if (i + 1 >= argc) {
                    std::fprintf(stderr, "error: %s needs a value\n", s.c_str());
                    return std::nullopt;
                }
                std::string key = s;
                if (key == "--output") {
                    key = "-o";
                } else if (key == "--workers") {
                    key = "--jobs";
                }
                a.options[std::move(key)] = argv[++i];
            } else if (s == "--json" || s == "--assign-ids" || s == "--progress" || s == "--verbose" ||
                       s == "--dry-run" || s == "--cycles") {
                a.flags.push_back(s);
            } else {
                std::fprintf(stderr, "error: unknown option %s\n", s.c_str());
                return std::nullopt;
            }
        } else {
            a.positional.push_back(std::move(s));
        }
    }
    return a;
}

std::optional<u64> parseNumber(const std::string& s) {
    if (s.empty() || s.size() > 18) {
        return std::nullopt;
    }
    u64 v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        v = v * 10 + static_cast<u64>(c - '0');
    }
    return v;
}

std::filesystem::path osPath(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string utf8(const std::filesystem::path& p) {
    const auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

std::string json(std::string_view s) {
    std::string out = "\"";
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out + "\"";
}

int fail(const Error& e) {
    std::fprintf(stderr, "error: %s%s%s\n", e.message.c_str(), e.context.empty() ? "" : ": ", e.context.c_str());
    return kFound;
}

int usage() {
    std::fputs("usage:\n"
               "  thesoryta scan <dir> [--root assets://] [--assign-ids] [--json]\n"
               "  thesoryta pack <dir> -o <out.tpack> [--name N] [--version V] [--kind base|patch|dlc] [--chunk-kib K] [--jobs N] [--json]\n"
               "  thesoryta unpack <pack> -o <dir>\n"
               "  thesoryta inspect <pack> [--json]\n"
               "  thesoryta verify <pack> [--jobs N] [--json]\n"
               "  thesoryta duplicates <dir> [--json]\n"
               "  thesoryta diff <base.tpack> <next.tpack> [--json]\n"
               "  thesoryta cache <stats|verify|cleanup> <dir> [--max-mib M] [--json]\n"
               "  thesoryta version\n"
               "exit codes: 0 ok, 1 failure or problems found, 2 usage error\n",
               stderr);
    return kUsage;
}

u32 jobsFrom(const Args& a) {
    if (auto j = a.option("--jobs")) {
        if (auto n = parseNumber(*j)) {
            return static_cast<u32>(std::min<u64>(*n, axiontela::JobSystem::kMaxWorkers));
        }
    }
    return std::min<u32>(std::max(1u, std::thread::hardware_concurrency()) - 1, 8);
}

int cmdScan(const Args& a) {
    if (a.positional.size() != 1) {
        return usage();
    }
    const auto root = osPath(a.positional[0]);
    ScanOptions o;
    if (auto r = a.option("--root")) {
        o.virtualRoot = *r;
    }
    axiontela::JobSystem jobs(jobsFrom(a));
    o.jobs = &jobs;
    auto scan = scanDirectory(root, o);
    if (!scan) {
        return fail(scan.error());
    }
    usize assigned = 0;
    if (a.flag("--assign-ids") && !scan->unidentified.empty()) {
        auto n = assignSidecarIds(root, *scan);
        if (!n) {
            return fail(n.error());
        }
        assigned = *n;
    }
    usize errors = 0;
    for (const auto& i : scan->issues) {
        errors += i.severity == ScanSeverity::Error ? 1 : 0;
    }
    if (a.flag("--json")) {
        std::string out = "{\"assets\":[";
        for (usize i = 0; i < scan->assets.size(); ++i) {
            const auto& m = scan->assets[i];
            out += (i ? "," : "") + std::string("{\"id\":") + json(m.id.toString()) + ",\"path\":" + json(m.virtualPath) +
                   ",\"type\":" + json(m.typeName) + ",\"size\":" + std::to_string(m.fileSize) +
                   ",\"hash\":" + json(m.contentHash.toString()) + "}";
        }
        out += "],\"unidentified\":[";
        for (usize i = 0; i < scan->unidentified.size(); ++i) {
            out += (i ? "," : "") + json(scan->unidentified[i]);
        }
        out += "],\"issues\":[";
        for (usize i = 0; i < scan->issues.size(); ++i) {
            const auto& is = scan->issues[i];
            const char* sev = is.severity == ScanSeverity::Error ? "error" : is.severity == ScanSeverity::Warning ? "warning" : "info";
            out += (i ? "," : "") + std::string("{\"code\":") + json(is.code) + ",\"severity\":" + json(sev) +
                   ",\"path\":" + json(is.path) + ",\"message\":" + json(is.message) + "}";
        }
        out += "],\"assigned\":" + std::to_string(assigned) + ",\"bytesHashed\":" + std::to_string(scan->bytesHashed) + "}\n";
        std::fputs(out.c_str(), stdout);
    } else {
        std::printf("%zu assets, %zu without sidecar, %zu issues (%zu errors), %llu bytes hashed\n", scan->assets.size(),
                    scan->unidentified.size(), scan->issues.size(), errors,
                    static_cast<unsigned long long>(scan->bytesHashed));
        for (const auto& is : scan->issues) {
            std::printf("  [%s] %s: %s\n", is.code.c_str(), is.path.c_str(), is.message.c_str());
        }
        if (assigned) {
            std::printf("wrote %zu sidecar ids\n", assigned);
        }
    }
    return errors ? kFound : kOk;
}

int cmdPack(const Args& a) {
    const auto out = a.option("-o");
    if (a.positional.size() != 1 || !out) {
        return usage();
    }
    PackageBuildOptions o;
    o.output = osPath(*out);
    if (auto n = a.option("--name")) {
        o.name = *n;
    }
    if (auto v = a.option("--version")) {
        o.version = *v;
    }
    if (auto k = a.option("--kind")) {
        if (*k == "base") {
            o.kind = PackageKind::Base;
        } else if (*k == "patch") {
            o.kind = PackageKind::Patch;
        } else if (*k == "dlc") {
            o.kind = PackageKind::Dlc;
        } else {
            return usage();
        }
    }
    if (auto c = a.option("--chunk-kib")) {
        auto n = parseNumber(*c);
        if (!n || *n == 0 || *n > 16 * 1024) {
            return usage();
        }
        o.chunkBytes = static_cast<u32>(*n * 1024);
    }
    if (auto comp = a.option("--compression")) {
        if (*comp == "none") {
            o.codec = codec_ids::kNone;
        } else if (*comp == "lz4") {
            o.codec = codec_ids::kLz4;
        } else if (*comp == "zstd") {
            o.codec = codec_ids::kZstd;
        } else {
            return usage();
        }
    }
    if (auto lvl = a.option("--compression-level")) {
        auto n = parseNumber(*lvl);
        if (!n || *n > 22) {
            return usage();
        }
        o.level = static_cast<int>(*n);
    }
    if (auto mb = a.option("--memory-budget")) {
        auto n = parseNumber(*mb);
        if (!n || *n == 0) {
            return usage();
        }
        o.memoryBudgetBytes = *n * 1024 * 1024;
    }
    if (a.flag("--progress") && !a.flag("--json")) {
        o.onProgress = [](u64 done, u64 total, u64 doneBytes, u64 totalBytes) {
            std::fprintf(stderr, "\rpacking %llu/%llu (%llu/%llu bytes)", static_cast<unsigned long long>(done),
                         static_cast<unsigned long long>(total), static_cast<unsigned long long>(doneBytes),
                         static_cast<unsigned long long>(totalBytes));
            if (done == total) {
                std::fprintf(stderr, "\n");
            }
        };
    }
    axiontela::JobSystem jobs(jobsFrom(a));
    o.jobs = &jobs;
    PackageBuilder b;
    const auto t0 = std::chrono::steady_clock::now();
    auto added = b.addDirectory(osPath(a.positional[0]));
    if (!added) {
        return fail(added.error());
    }
    if (a.flag("--dry-run")) {
        if (a.flag("--json")) {
            std::printf("{\"dryRun\":true,\"entries\":%zu,\"output\":%s}\n", *added, json(*out).c_str());
        } else {
            std::printf("[dry-run] would pack %zu assets into %s\n", *added, out->c_str());
        }
        return kOk;
    }
    auto r = b.build(o);
    if (!r) {
        return fail(r.error());
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (a.flag("--json")) {
        std::printf("{\"file\":%s,\"entries\":%llu,\"rawBytes\":%llu,\"storedBytes\":%llu,\"fileBytes\":%llu,"
                    "\"dedupedEntries\":%llu,\"dedupedChunks\":%llu,\"milliseconds\":%.1f}\n",
                    json(utf8(r->file)).c_str(), static_cast<unsigned long long>(r->entries),
                    static_cast<unsigned long long>(r->rawBytes), static_cast<unsigned long long>(r->storedBytes),
                    static_cast<unsigned long long>(r->info.fileBytes), static_cast<unsigned long long>(r->dedupedEntries),
                    static_cast<unsigned long long>(r->dedupedChunks), ms);
    } else {
        std::printf("packed %llu assets (%llu bytes) into %s (%llu bytes, %llu duplicate assets, %llu duplicate chunks) in %.1f ms\n",
                    static_cast<unsigned long long>(r->entries), static_cast<unsigned long long>(r->rawBytes),
                    utf8(r->file).c_str(), static_cast<unsigned long long>(r->info.fileBytes),
                    static_cast<unsigned long long>(r->dedupedEntries), static_cast<unsigned long long>(r->dedupedChunks), ms);
    }
    return kOk;
}

int cmdUnpack(const Args& a) {
    const auto out = a.option("-o");
    if (a.positional.size() != 1 || !out) {
        return usage();
    }
    auto pack = PackageReader::open(osPath(a.positional[0]));
    if (!pack) {
        return fail(pack.error());
    }
    auto n = (*pack)->extractAll(osPath(*out));
    if (!n) {
        return fail(n.error());
    }
    std::printf("extracted %zu files\n", *n);
    return kOk;
}

int cmdInspect(const Args& a) {
    if (a.positional.size() != 1) {
        return usage();
    }
    auto pack = PackageReader::open(osPath(a.positional[0]));
    if (!pack) {
        return fail(pack.error());
    }
    const auto& info = (*pack)->info();
    if (a.flag("--json")) {
        std::string out = "{\"id\":" + json(info.id.toString()) + ",\"name\":" + json(info.name) + ",\"version\":" +
                          json(info.version) + ",\"kind\":" + json(packageKindName(info.kind)) + ",\"format\":\"" +
                          std::to_string(info.formatMajor) + "." + std::to_string(info.formatMinor) +
                          "\",\"chunkBytes\":" + std::to_string(info.chunkBytes) + ",\"fileBytes\":" +
                          std::to_string(info.fileBytes) + ",\"chunks\":" + std::to_string((*pack)->chunks().size()) +
                          ",\"dependencies\":[";
        for (usize i = 0; i < info.dependencies.size(); ++i) {
            out += (i ? "," : "") + std::string("{\"name\":") + json(info.dependencies[i].name) + ",\"version\":" +
                   json(info.dependencies[i].version) + "}";
        }
        out += "],\"entries\":[";
        usize i = 0;
        for (const auto& e : (*pack)->entries()) {
            out += (i++ ? "," : "") + std::string("{\"id\":") + json(e.id.toString()) + ",\"path\":" + json(e.path) +
                   ",\"type\":" + json(e.typeName) + ",\"size\":" + std::to_string(e.size) + ",\"hash\":" +
                   json(e.contentHash.toString()) + ",\"chunks\":" + std::to_string(e.chunks.size()) +
                   ",\"removed\":" + (e.removed ? "true" : "false") + "}";
        }
        out += "]}\n";
        std::fputs(out.c_str(), stdout);
    } else {
        std::printf("%s %s (%s, format %u.%u, id %s)\n", info.name.c_str(), info.version.c_str(),
                    std::string(packageKindName(info.kind)).c_str(), info.formatMajor, info.formatMinor,
                    info.id.toString().c_str());
        std::printf("%zu entries, %zu chunks of up to %u bytes, %llu bytes on disk\n", (*pack)->entries().size(),
                    (*pack)->chunks().size(), info.chunkBytes, static_cast<unsigned long long>(info.fileBytes));
        for (const auto& d : info.dependencies) {
            std::printf("requires %s %s\n", d.name.c_str(), d.version.c_str());
        }
        for (const auto& e : (*pack)->entries()) {
            std::printf("  %-12s %10llu  %s%s\n", e.typeName.c_str(), static_cast<unsigned long long>(e.size), e.path.c_str(),
                        e.removed ? "  (removed)" : "");
        }
    }
    return kOk;
}

int cmdVerify(const Args& a) {
    if (a.positional.size() != 1) {
        return usage();
    }
    auto pack = PackageReader::open(osPath(a.positional[0]));
    if (!pack) {
        if (a.flag("--json")) {
            std::printf("{\"ok\":false,\"problems\":[%s]}\n", json(pack.error().message).c_str());
        }
        return fail(pack.error());
    }
    axiontela::JobSystem jobs(jobsFrom(a));
    const auto report = (*pack)->verify(&jobs);
    if (a.flag("--json")) {
        std::string out = std::string("{\"ok\":") + (report.ok() ? "true" : "false") + ",\"entries\":" +
                          std::to_string(report.entriesChecked) + ",\"chunks\":" + std::to_string(report.chunksChecked) +
                          ",\"bytes\":" + std::to_string(report.bytesChecked) + ",\"problems\":[";
        for (usize i = 0; i < report.problems.size(); ++i) {
            out += (i ? "," : "") + json(report.problems[i]);
        }
        out += "]}\n";
        std::fputs(out.c_str(), stdout);
    } else {
        std::printf("%s: %llu entries, %llu chunks, %llu bytes checked\n", report.ok() ? "ok" : "FAILED",
                    static_cast<unsigned long long>(report.entriesChecked), static_cast<unsigned long long>(report.chunksChecked),
                    static_cast<unsigned long long>(report.bytesChecked));
        for (const auto& p : report.problems) {
            std::printf("  %s\n", p.c_str());
        }
    }
    return report.ok() ? kOk : kFound;
}

int cmdDuplicates(const Args& a) {
    if (a.positional.size() != 1) {
        return usage();
    }
    axiontela::JobSystem jobs(jobsFrom(a));
    ScanOptions o;
    o.jobs = &jobs;
    auto scan = scanDirectory(osPath(a.positional[0]), o);
    if (!scan) {
        return fail(scan.error());
    }
    std::map<ContentHash, std::vector<const AssetMetadata*>> byHash;
    for (const auto& m : scan->assets) {
        if (m.fileSize > 0) {
            byHash[m.contentHash].push_back(&m);
        }
    }
    std::vector<std::vector<const AssetMetadata*>> groups;
    u64 wasted = 0;
    for (auto& [h, list] : byHash) {
        if (list.size() > 1) {
            wasted += list.front()->fileSize * (list.size() - 1);
            groups.push_back(std::move(list));
        }
    }
    if (a.flag("--json")) {
        std::string out = "{\"groups\":[";
        for (usize g = 0; g < groups.size(); ++g) {
            out += (g ? "," : "") + std::string("{\"hash\":") + json(groups[g].front()->contentHash.toString()) +
                   ",\"size\":" + std::to_string(groups[g].front()->fileSize) + ",\"paths\":[";
            for (usize i = 0; i < groups[g].size(); ++i) {
                out += (i ? "," : "") + json(groups[g][i]->virtualPath);
            }
            out += "]}";
        }
        out += "],\"wastedBytes\":" + std::to_string(wasted) + "}\n";
        std::fputs(out.c_str(), stdout);
    } else {
        for (const auto& g : groups) {
            std::printf("%llu bytes x %zu:\n", static_cast<unsigned long long>(g.front()->fileSize), g.size());
            for (const auto* m : g) {
                std::printf("  %s\n", m->virtualPath.c_str());
            }
        }
        std::printf("%zu duplicate groups, %llu bytes could be shared\n", groups.size(), static_cast<unsigned long long>(wasted));
    }
    return groups.empty() ? kOk : kFound;
}

int cmdDiff(const Args& a) {
    if (a.positional.size() != 2) {
        return usage();
    }
    auto base = PackageReader::open(osPath(a.positional[0]));
    if (!base) {
        return fail(base.error());
    }
    auto next = PackageReader::open(osPath(a.positional[1]));
    if (!next) {
        return fail(next.error());
    }
    const auto d = diffPackages(**base, **next);
    auto list = [](const std::vector<std::string>& v) {
        std::string s = "[";
        for (usize i = 0; i < v.size(); ++i) {
            s += (i ? "," : "") + json(v[i]);
        }
        return s + "]";
    };
    if (a.flag("--json")) {
        std::printf("{\"added\":%s,\"removed\":%s,\"changed\":%s,\"unchanged\":%zu,\"newChunkBytes\":%llu,\"reusedChunkBytes\":%llu}\n",
                    list(d.added).c_str(), list(d.removed).c_str(), list(d.changed).c_str(), d.unchanged.size(),
                    static_cast<unsigned long long>(d.newChunkBytes), static_cast<unsigned long long>(d.reusedChunkBytes));
    } else {
        for (const auto& p : d.added) {
            std::printf("+ %s\n", p.c_str());
        }
        for (const auto& p : d.removed) {
            std::printf("- %s\n", p.c_str());
        }
        for (const auto& p : d.changed) {
            std::printf("~ %s\n", p.c_str());
        }
        std::printf("%zu unchanged; patch needs %llu new chunk bytes (%llu reused)\n", d.unchanged.size(),
                    static_cast<unsigned long long>(d.newChunkBytes), static_cast<unsigned long long>(d.reusedChunkBytes));
    }
    return kOk;
}

int cmdCache(const Args& a) {
    if (a.positional.size() != 2) {
        return usage();
    }
    const std::string& action = a.positional[0];
    auto cache = DiskCache::open(osPath(a.positional[1]));
    if (!cache) {
        return fail(cache.error());
    }
    if (action == "stats") {
        auto s = (*cache)->stats();
        if (!s) {
            return fail(s.error());
        }
        std::printf(a.flag("--json") ? "{\"entries\":%llu,\"bytes\":%llu}\n" : "%llu entries, %llu bytes\n",
                    static_cast<unsigned long long>(s->entries), static_cast<unsigned long long>(s->bytes));
        return kOk;
    }
    if (action == "verify") {
        auto removed = (*cache)->verifyAll();
        if (!removed) {
            return fail(removed.error());
        }
        std::printf(a.flag("--json") ? "{\"removedCorrupt\":%llu}\n" : "removed %llu corrupt entries\n",
                    static_cast<unsigned long long>(*removed));
        return *removed ? kFound : kOk;
    }
    if (action == "cleanup") {
        const auto mib = a.option("--max-mib");
        const auto n = mib ? parseNumber(*mib) : std::nullopt;
        if (!n) {
            return usage();
        }
        auto freed = (*cache)->cleanup(*n * 1024 * 1024);
        if (!freed) {
            return fail(freed.error());
        }
        std::printf(a.flag("--json") ? "{\"freedBytes\":%llu}\n" : "freed %llu bytes\n", static_cast<unsigned long long>(*freed));
        return kOk;
    }
    return usage();
}

int cmdQuery(const Args& a) {
    if (a.positional.size() != 1) {
        return usage();
    }
    axiontela::JobSystem jobs(jobsFrom(a));
    ScanOptions so;
    if (auto r = a.option("--root")) {
        so.virtualRoot = *r;
    }
    so.jobs = &jobs;
    auto scanned = scanDirectory(osPath(a.positional[0]), so);
    if (!scanned) {
        return fail(scanned.error());
    }
    AssetRegistry reg;
    if (auto ok = reg.addBatch(std::move(scanned->assets)); !ok) {
        return fail(ok.error());
    }
    AssetQuery q;
    if (auto t = a.option("--type")) {
        q.type = AssetTypeId::of(*t);
    }
    if (auto tag = a.option("--tag")) {
        q.tags.push_back(*tag);
    }
    if (auto pre = a.option("--prefix")) {
        q.pathPrefix = *pre;
    }
    const auto hits = reg.query(q);
    if (a.flag("--json")) {
        std::string out = "{\"count\":" + std::to_string(hits.size()) + ",\"assets\":[";
        for (usize i = 0; i < hits.size(); ++i) {
            out += (i ? "," : "") + std::string("{\"id\":") + json(hits[i].id.toString()) + ",\"path\":" +
                   json(hits[i].virtualPath) + ",\"type\":" + json(hits[i].typeName) + "}";
        }
        out += "]}\n";
        std::fputs(out.c_str(), stdout);
    } else {
        std::printf("%zu matching assets\n", hits.size());
        for (const auto& m : hits) {
            std::printf("  %s  [%s]  %s\n", m.virtualPath.c_str(), m.typeName.c_str(), m.id.toString().c_str());
        }
    }
    return kOk;
}

int cmdDependencies(const Args& a) {
    if (a.positional.size() != 1) {
        return usage();
    }
    axiontela::JobSystem jobs(jobsFrom(a));
    ScanOptions so;
    if (auto r = a.option("--root")) {
        so.virtualRoot = *r;
    }
    so.jobs = &jobs;
    auto scanned = scanDirectory(osPath(a.positional[0]), so);
    if (!scanned) {
        return fail(scanned.error());
    }
    DependencyGraph graph;
    AssetRegistry reg;
    if (auto ok = reg.addBatch(scanned->assets); !ok) {
        return fail(ok.error());
    }
    for (const auto& m : scanned->assets) {
        graph.setDependencies(m.id, m.dependencies);
    }
    const auto cycles = graph.findCycles();
    const auto missing = graph.findMissing([&](AssetId id) { return reg.contains(id); });
    if (a.flag("--json")) {
        std::printf("{\"nodes\":%zu,\"edges\":%zu,\"cycles\":%zu,\"missing\":%zu}\n", graph.nodeCount(), graph.edgeCount(),
                    cycles.size(), missing.size());
    } else {
        std::printf("%zu nodes, %zu edges, %zu cycles, %zu missing required dependencies\n", graph.nodeCount(),
                    graph.edgeCount(), cycles.size(), missing.size());
    }
    return (!cycles.empty() || !missing.empty()) ? kFound : kOk;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        return usage();
    }
    const std::string cmd = argv[1];
    if (cmd == "version" || cmd == "--version") {
        std::printf("thesoryta %s (package format %u.%u)\n", THESORYTA_VERSION_STRING, kPackageFormatMajor, kPackageFormatMinor);
        return kOk;
    }
    if (cmd == "help" || cmd == "--help" || cmd == "-h") {
        usage();
        return kOk;
    }
    auto args = parseArgs(argc, argv, 2);
    if (!args) {
        return kUsage;
    }
    if (cmd == "scan") {
        return cmdScan(*args);
    }
    if (cmd == "pack") {
        return cmdPack(*args);
    }
    if (cmd == "unpack") {
        return cmdUnpack(*args);
    }
    if (cmd == "inspect") {
        return cmdInspect(*args);
    }
    if (cmd == "verify") {
        return cmdVerify(*args);
    }
    if (cmd == "duplicates") {
        return cmdDuplicates(*args);
    }
    if (cmd == "diff") {
        return cmdDiff(*args);
    }
    if (cmd == "cache") {
        return cmdCache(*args);
    }
    if (cmd == "query") {
        return cmdQuery(*args);
    }
    if (cmd == "dependencies") {
        return cmdDependencies(*args);
    }
    std::fprintf(stderr, "error: unknown command '%s'\n", cmd.c_str());
    return usage();
}
