#include <thesoryta/registry/AssetIndex.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <map>
#include <unordered_map>

#include <axiontela/io/FileIo.hpp>
#include <axiontela/serialization/ByteStream.hpp>
#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/registry/FormatDetection.hpp>
#include <thesoryta/vfs/RandomAccessFile.hpp>
#include <thesoryta/vfs/VirtualPath.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace fs = std::filesystem;

namespace {

constexpr char kIndexMagic[8] = {'T', 'S', 'I', 'D', 'X', '\0', '\r', '\n'};
constexpr usize kIndexHeaderBytes = 8 + 4 + 8 + 32; // magic · schema · payload bytes · payload sha256

std::string toUtf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

i64 toUnixNs(fs::file_time_type t) {
#if defined(_LIBCPP_VERSION)
    // libc++ 에는 clock_cast 가 없다. libc++ 의 file_clock 은 Unix epoch 기준이라 경과 시간을 그대로 쓴다
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
#else
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
    return std::chrono::duration_cast<std::chrono::nanoseconds>(sys.time_since_epoch()).count();
#endif
}

i64 nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool hasSuffix(std::string_view s, std::string_view suffix) noexcept {
    return s.size() > suffix.size() && s.ends_with(suffix);
}

// 파일 해시 (스트리밍 — 큰 파일도 메모리에 다 올리지 않는다) + 앞부분 (형식 판별)
struct HashResult {
    ContentHash hash;
    std::vector<u8> header;
    u64 size = 0;
};

Result<HashResult> hashFile(const fs::path& path, bool computeHash, const SecurityLimits& limits) {
    auto f = RandomAccessFile::open(path);
    if (!f) {
        return std::unexpected(f.error());
    }
    HashResult r;
    r.size = f->size();
    if (r.size > limits.maxFileBytes) {
        return makeError(ErrorCode::OutOfRange, "file is larger than maxFileBytes", toUtf8(path));
    }
    r.header.resize(static_cast<usize>(std::min<u64>(r.size, kFormatSniffBytes)));
    if (auto ok = readExact(*f, 0, r.header); !ok) {
        return std::unexpected(ok.error());
    }
    if (computeHash) {
        ContentHasher hasher;
        std::vector<u8> buf(1u << 20);
        u64 at = 0;
        while (at < r.size) {
            const usize want = static_cast<usize>(std::min<u64>(buf.size(), r.size - at));
            auto n = f->readAt(at, std::span<u8>(buf.data(), want));
            if (!n) {
                return std::unexpected(n.error());
            }
            if (*n == 0) {
                return makeError(ErrorCode::IoError, "file shrank while hashing", toUtf8(path));
            }
            hasher.update(std::span<const u8>(buf.data(), *n));
            at += *n;
        }
        r.hash = hasher.finish();
    }
    return r;
}

Result<std::optional<AssetMetadata>> readTmeta(const fs::path& sidecar, const SecurityLimits& limits) {
    std::error_code ec;
    if (!fs::exists(sidecar, ec)) {
        return std::optional<AssetMetadata>{};
    }
    auto text = axiontela::io::readFile(sidecar);
    if (!text) {
        return std::unexpected(text.error());
    }
    auto m = parseSidecar(*text, limits);
    if (!m) {
        return std::unexpected(m.error());
    }
    return std::optional<AssetMetadata>(std::move(*m));
}

} // namespace

bool ScanResult::ok() const noexcept {
    return std::none_of(issues.begin(), issues.end(), [](const ScanIssue& i) { return i.severity == ScanSeverity::Error; });
}

Result<void> saveIndex(const fs::path& file, std::span<const AssetMetadata> assets) {
    std::vector<u8> payload;
    {
        axiontela::ByteWriter w(payload);
        w.varU(assets.size());
    }
    std::vector<u8> one;
    for (const auto& m : assets) {
        one.clear();
        encodeMetadata(m, one);
        axiontela::ByteWriter w(payload);
        w.varU(one.size());
        w.bytes(one);
    }
    std::vector<u8> out;
    out.reserve(kIndexHeaderBytes + payload.size());
    axiontela::ByteWriter w(out);
    w.bytes(kIndexMagic, sizeof(kIndexMagic));
    w.fixed32(kIndexSchemaVersion);
    w.fixed64(payload.size());
    const auto digest = ContentHash::of(payload);
    w.bytes(digest.bytes);
    w.bytes(payload);
    if (auto dir = file.parent_path(); !dir.empty()) {
        if (auto ok = axiontela::io::createDirectories(dir); !ok) {
            return ok;
        }
    }
    return axiontela::io::writeFileAtomic(file, std::string_view(reinterpret_cast<const char*>(out.data()), out.size()));
}

Result<std::vector<AssetMetadata>> loadIndex(const fs::path& file, const SecurityLimits& limits) {
    auto f = RandomAccessFile::open(file);
    if (!f) {
        return std::unexpected(f.error());
    }
    const std::string ctx = axiontela::io::displayPath(file);
    if (f->size() < kIndexHeaderBytes) {
        return makeError(ErrorCode::ValidationFailed, "index file is truncated", ctx);
    }
    std::array<u8, kIndexHeaderBytes> header{};
    if (auto ok = readExact(*f, 0, header); !ok) {
        return std::unexpected(ok.error());
    }
    if (std::memcmp(header.data(), kIndexMagic, sizeof(kIndexMagic)) != 0) {
        return makeError(ErrorCode::ValidationFailed, "not a Thesoryta index file (bad magic)", ctx);
    }
    axiontela::ByteReader hr(std::span<const u8>(header).subspan(8));
    const u32 schema = hr.fixed32();
    const u64 payloadBytes = hr.fixed64();
    ContentHash expected;
    std::memcpy(expected.bytes.data(), header.data() + 20, 32);
    if (schema != kIndexSchemaVersion) {
        // 마이그레이션 표: 지금은 v1 만 있다. 새 판이 생기면 여기서 옛 판을 읽어 올린다
        return makeError(ErrorCode::VersionMismatch, "unsupported index schema " + std::to_string(schema), ctx);
    }
    if (payloadBytes != f->size() - kIndexHeaderBytes || payloadBytes > limits.maxTocBytes * 16) {
        return makeError(ErrorCode::ValidationFailed, "index payload size does not match the file", ctx);
    }
    std::vector<u8> payload(static_cast<usize>(payloadBytes));
    if (auto ok = readExact(*f, kIndexHeaderBytes, payload); !ok) {
        return std::unexpected(ok.error());
    }
    if (ContentHash::of(payload) != expected) {
        return makeError(ErrorCode::ValidationFailed, "index checksum mismatch (corrupted — rebuild with a scan)", ctx);
    }
    axiontela::ByteReader r(payload);
    const u64 count = r.varU();
    if (r.error() || count > limits.maxEntries || count > r.remaining()) {
        return makeError(ErrorCode::ValidationFailed, "index entry count is invalid", ctx);
    }
    std::vector<AssetMetadata> out;
    out.reserve(static_cast<usize>(count));
    for (u64 i = 0; i < count; ++i) {
        const u64 n = r.varU();
        const u8* p = (r.error() || n > r.remaining()) ? nullptr : r.take(static_cast<usize>(n));
        if (p == nullptr) {
            return makeError(ErrorCode::ValidationFailed, "index entry is truncated", ctx);
        }
        auto m = decodeMetadata(std::span<const u8>(p, static_cast<usize>(n)), limits);
        if (!m) {
            Error e = m.error();
            e.code = ErrorCode::ValidationFailed;
            e.context = ctx + " entry " + std::to_string(i);
            return std::unexpected(std::move(e));
        }
        out.push_back(std::move(*m));
    }
    if (!r.atEnd()) {
        return makeError(ErrorCode::ValidationFailed, "index has trailing bytes", ctx);
    }
    return out;
}

Result<ScanResult> scanDirectory(const fs::path& root, const ScanOptions& options) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        return makeError(ErrorCode::NotFound, "scan root is not a folder", axiontela::io::displayPath(root));
    }
    auto vroot = VirtualPath::parse(options.virtualRoot, options.limits);
    if (!vroot) {
        return std::unexpected(vroot.error());
    }
    const auto& limits = options.limits;
    ScanResult result;

    struct Source {
        std::string rel; // '/' 구분 상대 경로
        fs::path path;
    };
    std::vector<Source> sources;
    std::vector<std::string> sidecars; // 상대 경로

    // 1. 걷기 — 링크를 따라가지 않는다 (루트 밖으로 나가지 않게)
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        return makeSystemError(ec, "cannot list scan root", axiontela::io::displayPath(root));
    }
    for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            return makeSystemError(ec, "cannot list folder", axiontela::io::displayPath(root));
        }
        const fs::path& p = it->path();
        const std::string name = toUtf8(p.filename());
        if (std::find(options.ignoreNames.begin(), options.ignoreNames.end(), name) != options.ignoreNames.end()) {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        const std::string rel = toUtf8(p.lexically_relative(root));
        if (it->is_symlink(ec)) {
            result.issues.push_back({ScanSeverity::Warning, "S5", rel, "symbolic link skipped"});
            it.disable_recursion_pending();
            continue;
        }
        if (static_cast<u32>(it.depth()) + 1 > limits.maxPathDepth) {
            result.issues.push_back({ScanSeverity::Warning, "S5", rel, "folder is deeper than maxPathDepth"});
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory(ec)) {
            continue;
        }
        if (!it->is_regular_file(ec)) {
            continue;
        }
        ++result.filesVisited;
        auto norm = normalizeRelativePath(rel, limits);
        if (!norm || *norm != rel) {
            result.issues.push_back({ScanSeverity::Warning, "S5", rel,
                                     norm ? "path is not portable" : "path is not portable: " + norm.error().message});
            continue;
        }
        bool isSidecar = hasSuffix(rel, kSidecarSuffix);
        for (const auto& s : options.extraSidecarSuffixes) {
            isSidecar = isSidecar || hasSuffix(rel, s);
        }
        if (isSidecar) {
            sidecars.push_back(rel);
            continue;
        }
        if (result.filesVisited > limits.maxEntries) {
            return makeError(ErrorCode::OutOfRange, "too many files (maxEntries)", axiontela::io::displayPath(root));
        }
        sources.push_back({rel, p});
    }
    std::sort(sources.begin(), sources.end(), [](const Source& a, const Source& b) { return a.rel < b.rel; });

    // 2. 원본마다 해시 · 메타데이터 (병렬 가능)
    struct Item {
        AssetMetadata meta;
        bool identified = false;
        std::optional<ScanIssue> issue;
        bool skip = false;
        u64 hashed = 0;
    };
    std::vector<Item> items(sources.size());
    std::unordered_map<std::string, const AssetMetadata*> previous;
    if (options.previous != nullptr) {
        for (const auto& m : *options.previous) {
            previous.emplace(m.virtualPath, &m);
        }
    }
    auto work = [&](usize begin, usize end) {
        for (usize i = begin; i < end; ++i) {
            const Source& s = sources[i];
            Item& item = items[i];
            AssetMetadata& m = item.meta;
            auto vp = vroot->join(s.rel, limits);
            if (!vp) {
                item.skip = true;
                item.issue = ScanIssue{ScanSeverity::Warning, "S5", s.rel, vp.error().message};
                continue;
            }
            m.virtualPath = vp->toString();
            m.sourcePath = s.rel;
            m.name = std::string(vp->filename());
            std::error_code fec;
            const auto mtime = fs::last_write_time(s.path, fec);
            if (!fec) {
                m.modifiedNs = toUnixNs(mtime);
            }
            const u64 size = static_cast<u64>(fs::file_size(s.path, fec));
            const AssetMetadata* prev = nullptr;
            if (options.reuseHashIfUnchanged) {
                if (auto p = previous.find(m.virtualPath); p != previous.end()) {
                    prev = p->second;
                    if (prev->fileSize != size || prev->modifiedNs != m.modifiedNs || prev->contentHash.isZero()) {
                        prev = nullptr;
                    }
                }
            }
            auto hr = hashFile(s.path, options.computeHashes && prev == nullptr, limits);
            if (!hr) {
                item.skip = true;
                item.issue = ScanIssue{ScanSeverity::Warning, "S5", s.rel, hr.error().message};
                continue;
            }
            m.fileSize = hr->size;
            m.contentHash = prev != nullptr ? prev->contentHash : hr->hash;
            if (prev == nullptr && options.computeHashes) {
                item.hashed = hr->size;
            }
            const auto det = detectFormat(vp->extension(), hr->header);
            m.typeName = det.typeName;
            m.properties.insert_or_assign("source.format", PropertyValue{det.format});
            m.importer = "file";
            m.importerVersion = 1;

            // 사이드카: .tmeta 우선, 없으면 외부 형식
            fs::path tmeta = s.path;
            tmeta += fs::path(std::string(kSidecarSuffix));
            auto side = readTmeta(tmeta, limits);
            if (side && !*side && options.externalSidecar) {
                side = options.externalSidecar(s.path);
            }
            if (!side) {
                item.issue = ScanIssue{ScanSeverity::Warning, "S1", s.rel, "sidecar is broken: " + side.error().message};
                m.id = AssetId::fromPath(m.virtualPath);
                continue;
            }
            if (!*side) {
                item.issue = ScanIssue{ScanSeverity::Warning, "S2", s.rel, "no sidecar — using the path id"};
                m.id = AssetId::fromPath(m.virtualPath);
                continue;
            }
            const AssetMetadata& sm = **side;
            item.identified = true;
            m.id = sm.id;
            if (!sm.typeName.empty()) {
                m.typeName = sm.typeName;
            }
            if (!sm.name.empty()) {
                m.name = sm.name;
            }
            if (!sm.importer.empty()) {
                m.importer = sm.importer;
                m.importerVersion = sm.importerVersion;
            }
            m.importSettings = sm.importSettings;
            m.tags = sm.tags;
            m.dependencies = sm.dependencies;
            m.author = sm.author;
            m.license = sm.license;
            m.compression = sm.compression;
            m.platform = sm.platform;
            for (const auto& [k, v] : sm.properties) {
                m.properties.insert_or_assign(k, v);
            }
            m.importedNs = nowNs();
        }
    };
    axiontela::parallelFor(options.jobs, items.size(), 16, work);

    // 3. id 충돌 (S3 · S6)
    std::map<AssetId, std::vector<usize>> byId;
    for (usize i = 0; i < items.size(); ++i) {
        Item& item = items[i];
        if (item.issue) {
            result.issues.push_back(*item.issue);
        }
        if (item.skip) {
            continue;
        }
        result.bytesHashed += item.hashed;
        if (!item.identified) {
            result.unidentified.push_back(sources[i].rel);
        }
        byId[item.meta.id].push_back(i);
    }
    for (auto& [id, idx] : byId) {
        if (idx.size() == 1) {
            result.assets.push_back(std::move(items[idx[0]].meta));
            continue;
        }
        const ContentHash& h0 = items[idx[0]].meta.contentHash;
        const bool same = std::all_of(idx.begin(), idx.end(), [&](usize i) { return items[i].meta.contentHash == h0; });
        if (same && options.computeHashes) {
            for (usize k = 1; k < idx.size(); ++k) {
                result.issues.push_back({ScanSeverity::Info, "S6", sources[idx[k]].rel,
                                         "copy of " + sources[idx[0]].rel + " (same id, same content)"});
            }
            result.assets.push_back(std::move(items[idx[0]].meta));
        } else {
            std::string list;
            for (const usize i : idx) {
                list += (list.empty() ? "" : ", ") + sources[i].rel;
            }
            for (const usize i : idx) {
                result.issues.push_back({ScanSeverity::Error, "S3", sources[i].rel,
                                         "id " + id.toString() + " is used by files with different content: " + list});
            }
        }
    }
    std::sort(result.assets.begin(), result.assets.end(),
              [](const AssetMetadata& a, const AssetMetadata& b) { return a.virtualPath < b.virtualPath; });

    // 4. 짝 없는 사이드카 (S4)
    std::unordered_map<std::string, bool> sourceSet;
    for (const auto& s : sources) {
        sourceSet.emplace(s.rel, true);
    }
    for (const auto& sc : sidecars) {
        std::string_view base = sc;
        if (hasSuffix(base, kSidecarSuffix)) {
            base.remove_suffix(kSidecarSuffix.size());
        } else {
            for (const auto& suf : options.extraSidecarSuffixes) {
                if (hasSuffix(base, suf)) {
                    base.remove_suffix(suf.size());
                    break;
                }
            }
        }
        if (!sourceSet.contains(std::string(base))) {
            result.issues.push_back({ScanSeverity::Warning, "S4", sc, "sidecar has no source file"});
        }
    }
    std::stable_sort(result.issues.begin(), result.issues.end(),
                     [](const ScanIssue& a, const ScanIssue& b) { return a.path < b.path; });
    return result;
}

Result<usize> assignSidecarIds(const fs::path& root, ScanResult& scan, const std::function<AssetId()>& newId) {
    if (!scan.ok()) {
        return makeError(ErrorCode::ValidationFailed, "scan has errors (S3) — fix them before assigning ids");
    }
    usize written = 0;
    for (const auto& rel : scan.unidentified) {
        auto it = std::find_if(scan.assets.begin(), scan.assets.end(),
                               [&](const AssetMetadata& m) { return m.sourcePath == rel; });
        if (it == scan.assets.end()) {
            continue;
        }
        AssetMetadata side;
        side.id = newId ? newId() : AssetId::generate();
        side.typeName = it->typeName;
        side.importer = it->importer;
        side.importerVersion = it->importerVersion;
        const std::string text = writeSidecar(side);
        fs::path target = root / fs::path(std::u8string(reinterpret_cast<const char8_t*>(rel.data()), rel.size()));
        target += fs::path(std::string(kSidecarSuffix));
        std::error_code ec;
        if (fs::exists(target, ec)) {
            // 깨진 사이드카는 덮어쓰지 않는다 — 사람이 고칠 정보가 있을 수 있다
            continue;
        }
        if (auto ok = axiontela::io::writeFileAtomic(target, text); !ok) {
            return std::unexpected(ok.error());
        }
        it->id = side.id;
        ++written;
    }
    std::erase_if(scan.unidentified, [&](const std::string& rel) {
        const fs::path t = root / fs::path(std::u8string(reinterpret_cast<const char8_t*>(rel.data()), rel.size()));
        std::error_code ec;
        return fs::exists(fs::path(t) += fs::path(std::string(kSidecarSuffix)), ec);
    });
    return written;
}

} // namespace thesoryta
