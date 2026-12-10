#include <thesoryta/package/Package.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>

#include <axiontela/io/FileIo.hpp>
#include <axiontela/serialization/ByteStream.hpp>
#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/core/Checked.hpp>
#include <thesoryta/registry/AssetIndex.hpp>
#include <thesoryta/registry/FormatDetection.hpp>
#include <thesoryta/vfs/VirtualPath.hpp>

#include "PackageFormat.hpp"

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace fs = std::filesystem;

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

// 출력 파일 — 같은 폴더의 임시 파일에 쓰고 끝나면 이름을 바꾼다 (중간에 실패하면 옛 파일이 그대로 남는다)
class TempOutput {
public:
    ~TempOutput() {
        if (m_stream.is_open()) {
            m_stream.close();
        }
        if (!m_committed && !m_temp.empty()) {
            std::error_code ec;
            fs::remove(m_temp, ec);
        }
    }

    Result<void> open(const fs::path& target) {
        m_target = target;
        m_temp = target;
        m_temp += ".tmp-" + AssetId::generate().toString().substr(0, 12);
        std::error_code ec;
        if (target.has_parent_path()) {
            fs::create_directories(target.parent_path(), ec);
        }
        m_stream.open(m_temp, std::ios::binary | std::ios::trunc);
        if (!m_stream) {
            return makeError(ErrorCode::IoError, "cannot create output file", axiontela::io::displayPath(m_temp));
        }
        return {};
    }

    Result<void> write(std::span<const u8> bytes) {
        m_stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!m_stream) {
            return makeError(ErrorCode::IoError, "write failed", axiontela::io::displayPath(m_temp));
        }
        return {};
    }

    Result<void> writeAt(u64 offset, std::span<const u8> bytes) {
        m_stream.seekp(static_cast<std::streamoff>(offset));
        return write(bytes);
    }

    Result<void> commit() {
        m_stream.flush();
        const bool good = static_cast<bool>(m_stream);
        m_stream.close();
        if (!good || m_stream.fail()) {
            return makeError(ErrorCode::IoError, "cannot finish output file", axiontela::io::displayPath(m_temp));
        }
        std::error_code ec;
        fs::rename(m_temp, m_target, ec);
        if (ec) {
            return makeError(ErrorCode::IoError, "cannot replace output file: " + ec.message(),
                             axiontela::io::displayPath(m_target));
        }
        m_committed = true;
        return {};
    }

private:
    fs::path m_target;
    fs::path m_temp;
    std::ofstream m_stream;
    bool m_committed = false;
};

// 원본 바이트를 chunkBytes 씩 차례로 준다 (파일은 흘려 읽는다)
class ChunkSource {
public:
    static Result<ChunkSource> forBytes(const std::vector<u8>& bytes) {
        ChunkSource s;
        s.m_bytes = &bytes;
        s.m_size = bytes.size();
        return s;
    }
    static Result<ChunkSource> forFile(const fs::path& path) {
        auto f = RandomAccessFile::open(path);
        if (!f) {
            return std::unexpected(f.error());
        }
        ChunkSource s;
        s.m_size = f->size();
        s.m_file = std::make_unique<RandomAccessFile>(std::move(*f));
        return s;
    }
    [[nodiscard]] u64 size() const noexcept { return m_size; }
    Result<void> read(u64 offset, std::span<u8> dst) const {
        if (m_bytes != nullptr) {
            std::memcpy(dst.data(), m_bytes->data() + offset, dst.size());
            return {};
        }
        return readExact(*m_file, offset, dst);
    }

private:
    const std::vector<u8>* m_bytes = nullptr;
    std::unique_ptr<RandomAccessFile> m_file;
    u64 m_size = 0;
};

struct RawKey {
    ContentHash hash;
    u32 size = 0;
    friend auto operator<=>(const RawKey&, const RawKey&) = default;
};

} // namespace

Result<void> PackageBuilder::addBytes(std::string_view path, std::vector<u8> bytes, PackageAddOptions options) {
    auto norm = normalizeRelativePath(path);
    if (!norm) {
        return std::unexpected(norm.error());
    }
    if (norm->empty()) {
        return makeError(ErrorCode::InvalidArgument, "package entry path is empty");
    }
    m_items.push_back(Item{std::move(*norm), std::move(bytes), std::move(options), false, {}});
    return {};
}

Result<void> PackageBuilder::addFile(std::string_view path, const fs::path& source, PackageAddOptions options) {
    auto norm = normalizeRelativePath(path);
    if (!norm) {
        return std::unexpected(norm.error());
    }
    if (norm->empty()) {
        return makeError(ErrorCode::InvalidArgument, "package entry path is empty");
    }
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) {
        return makeError(ErrorCode::NotFound, "source is not a regular file", axiontela::io::displayPath(source));
    }
    m_items.push_back(Item{std::move(*norm), source, std::move(options), false, {}});
    return {};
}

Result<usize> PackageBuilder::addDirectory(const fs::path& dir, std::string_view prefix) {
    std::string pre;
    if (!prefix.empty()) {
        auto norm = normalizeRelativePath(prefix);
        if (!norm) {
            return std::unexpected(norm.error());
        }
        pre = norm->empty() ? std::string{} : *norm + "/";
    }
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        return makeError(ErrorCode::NotFound, "not a directory", axiontela::io::displayPath(dir));
    }
    static constexpr std::string_view kIgnored[] = {".git", ".svn", ".thesoryta", ".DS_Store", "Thumbs.db"};
    std::vector<std::pair<std::string, fs::path>> files;
    fs::recursive_directory_iterator it(dir, fs::directory_options::none, ec);
    if (ec) {
        return makeError(ErrorCode::IoError, "cannot list directory: " + ec.message(), axiontela::io::displayPath(dir));
    }
    for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            return makeError(ErrorCode::IoError, "cannot list directory: " + ec.message(), axiontela::io::displayPath(dir));
        }
        const fs::path& p = it->path();
        const std::u8string name8 = p.filename().u8string();
        const std::string_view name(reinterpret_cast<const char*>(name8.data()), name8.size());
        if (std::find(std::begin(kIgnored), std::end(kIgnored), name) != std::end(kIgnored)) {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        // 링크는 따라가지 않는다 — 폴더 밖 파일이 패키지로 새어 들어가지 않게
        if (it->is_symlink(ec)) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) {
            continue;
        }
        if (name.ends_with(kSidecarSuffix)) {
            continue;
        }
        const std::u8string rel8 = fs::relative(p, dir, ec).generic_u8string();
        if (ec) {
            return makeError(ErrorCode::IoError, "cannot compute relative path", axiontela::io::displayPath(p));
        }
        files.emplace_back(std::string(reinterpret_cast<const char*>(rel8.data()), rel8.size()), p);
    }
    std::sort(files.begin(), files.end());
    usize added = 0;
    for (auto& [rel, path] : files) {
        PackageAddOptions o;
        o.compress = !isPrecompressedFormat(extensionOf(rel));
        fs::path sidecar = path;
        sidecar += fs::path(std::string(kSidecarSuffix));
        if (fs::is_regular_file(sidecar, ec)) {
            auto text = axiontela::io::readFile(sidecar);
            if (!text) {
                return std::unexpected(text.error());
            }
            auto meta = parseSidecar(*text);
            if (!meta) {
                Error e = meta.error();
                e.context = axiontela::io::displayPath(sidecar);
                return std::unexpected(std::move(e));
            }
            o.metadata = std::move(*meta);
        }
        if (auto ok = addFile(pre + rel, path, std::move(o)); !ok) {
            return std::unexpected(ok.error());
        }
        ++added;
    }
    return added;
}

Result<void> PackageBuilder::addRemoval(std::string_view path, AssetId id) {
    auto norm = normalizeRelativePath(path);
    if (!norm) {
        return std::unexpected(norm.error());
    }
    if (norm->empty() || !id.valid()) {
        return makeError(ErrorCode::InvalidArgument, "removal needs a path and a valid id");
    }
    m_items.push_back(Item{std::move(*norm), std::monostate{}, {}, true, id});
    return {};
}

Result<PackageBuildResult> PackageBuilder::build(const PackageBuildOptions& options) const {
    const auto& limits = options.limits;
    if (options.output.empty()) {
        return makeError(ErrorCode::InvalidArgument, "package output path is empty");
    }
    if (options.chunkBytes < detail::kMinChunkBytes || options.chunkBytes > limits.maxChunkBytes) {
        return makeError(ErrorCode::InvalidArgument, "chunkBytes must be between " + std::to_string(detail::kMinChunkBytes) +
                                                         " and maxChunkBytes");
    }
    if (options.name.empty() || options.name.size() > 256 || options.version.size() > 64 || !isValidUtf8(options.name) ||
        !isValidUtf8(options.version)) {
        return makeError(ErrorCode::InvalidArgument, "package name (1..256 bytes) or version (<= 64 bytes) is invalid");
    }
    if (options.minSavingsRatio < 0.0 || options.minSavingsRatio >= 1.0) {
        return makeError(ErrorCode::InvalidArgument, "minSavingsRatio must be in [0, 1)");
    }
    if (options.dependencies.size() > 4096) {
        return makeError(ErrorCode::OutOfRange, "too many package dependencies");
    }
    for (const auto& d : options.dependencies) {
        if (d.name.size() > 256 || d.version.size() > 64) {
            return makeError(ErrorCode::InvalidArgument, "package dependency name or version is too long", d.name);
        }
    }
    if (m_items.size() > limits.maxEntries) {
        return makeError(ErrorCode::OutOfRange, "too many package entries");
    }
    const CompressionRegistry builtins = CompressionRegistry::withBuiltins();
    const CompressionRegistry& codecs = options.codecs ? *options.codecs : builtins;
    const ICompressionCodec* codec = nullptr;
    if (options.codec != codec_ids::kNone) {
        codec = codecs.find(options.codec);
        if (codec == nullptr) {
            return makeError(ErrorCode::Unsupported,
                             "compression codec '" + std::string(codecName(options.codec)) + "' is not registered");
        }
    }

    // 경로 순 (결정적 결과 · 리더의 정렬 규칙)
    std::vector<const Item*> items;
    items.reserve(m_items.size());
    for (const auto& item : m_items) {
        items.push_back(&item);
    }
    std::sort(items.begin(), items.end(), [](const Item* a, const Item* b) { return a->path < b->path; });
    for (usize i = 1; i < items.size(); ++i) {
        if (items[i - 1]->path == items[i]->path) {
            return makeError(ErrorCode::AlreadyExists, "package entry path appears twice", items[i]->path);
        }
    }
    // 파일과 같은 이름의 디렉터리 ("a" 와 "a/b") 는 VFS 에서 모호하다
    for (usize i = 1; i < items.size(); ++i) {
        const std::string& prev = items[i - 1]->path;
        if (items[i]->path.size() > prev.size() && items[i]->path.starts_with(prev) && items[i]->path[prev.size()] == '/') {
            return makeError(ErrorCode::AlreadyExists, "package entry is both a file and a directory", prev);
        }
    }

    TempOutput out;
    if (auto ok = out.open(options.output); !ok) {
        return std::unexpected(ok.error());
    }
    std::array<u8, kPackageHeaderBytes> zeroHeader{};
    if (auto ok = out.write(zeroHeader); !ok) {
        return std::unexpected(ok.error());
    }

    PackageBuildResult result;
    std::vector<PackageChunk> chunks;
    std::vector<PackageEntry> entries;
    entries.reserve(items.size());
    std::map<RawKey, u32> chunkByRaw;
    std::set<ContentHash> entryHashes;
    std::set<AssetId> ids;
    u64 dataBytes = 0;
    const u32 cb = options.chunkBytes;
    // 한 번에 다루는 청크 수 (메모리 = batch × chunkBytes)
    const usize batch = std::max<usize>(4, (16ull * 1024 * 1024) / cb);

    struct Work {
        std::vector<u8> raw;
        ContentHash rawHash;
        std::vector<u8> compressed; // 비면 raw 그대로 저장
        bool duplicate = false;
        Result<void> status;
    };
    std::vector<Work> work;

    for (const Item* item : items) {
        PackageEntry e;
        e.path = item->path;
        if (item->removed) {
            e.id = item->removedId;
            e.removed = true;
            if (options.kind != PackageKind::Patch) {
                return makeError(ErrorCode::InvalidArgument, "removal markers are only allowed in patch packages", e.path);
            }
            if (!ids.insert(e.id).second) {
                return makeError(ErrorCode::AlreadyExists, "asset id appears twice", e.path);
            }
            entries.push_back(std::move(e));
            continue;
        }
        auto src = std::holds_alternative<std::vector<u8>>(item->source)
                       ? ChunkSource::forBytes(std::get<std::vector<u8>>(item->source))
                       : ChunkSource::forFile(std::get<fs::path>(item->source));
        if (!src) {
            Error err = src.error();
            err.context = e.path;
            return std::unexpected(std::move(err));
        }
        e.size = src->size();
        if (e.size > limits.maxDecompressedBytes) {
            return makeError(ErrorCode::OutOfRange, "entry is larger than maxDecompressedBytes", e.path);
        }
        const bool compressThis = codec != nullptr && item->options.compress;
        ContentHasher hasher;
        const u64 chunkCount = (e.size + cb - 1) / cb;
        for (u64 first = 0; first < chunkCount; first += batch) {
            const usize n = static_cast<usize>(std::min<u64>(batch, chunkCount - first));
            work.resize(n);
            for (usize k = 0; k < n; ++k) {
                const u64 off = (first + k) * cb;
                work[k].raw.resize(static_cast<usize>(std::min<u64>(cb, e.size - off)));
                work[k].compressed.clear();
                work[k].duplicate = false;
                work[k].status = {};
                if (auto ok = src->read(off, work[k].raw); !ok) {
                    Error err = ok.error();
                    err.context = e.path;
                    return std::unexpected(std::move(err));
                }
                hasher.update(work[k].raw);
            }
            axiontela::parallelFor(options.jobs, n, 1, [&](usize b, usize end) {
                for (usize k = b; k < end; ++k) {
                    work[k].rawHash = ContentHash::of(work[k].raw);
                }
            });
            // 중복 판정은 차례로 (결정적 색인)
            std::map<RawKey, usize> inBatch;
            for (usize k = 0; k < n; ++k) {
                const RawKey key{work[k].rawHash, static_cast<u32>(work[k].raw.size())};
                if (chunkByRaw.contains(key) || !inBatch.emplace(key, k).second) {
                    work[k].duplicate = true;
                }
            }
            if (compressThis) {
                axiontela::parallelFor(options.jobs, n, 1, [&](usize b, usize end) {
                    for (usize k = b; k < end; ++k) {
                        if (work[k].duplicate) {
                            continue;
                        }
                        auto c = codec->compress(work[k].raw, options.level);
                        if (!c) {
                            work[k].status = std::unexpected(c.error());
                            continue;
                        }
                        const double limit = static_cast<double>(work[k].raw.size()) * (1.0 - options.minSavingsRatio);
                        if (!c->empty() && static_cast<double>(c->size()) < limit && c->size() < work[k].raw.size()) {
                            work[k].compressed = std::move(*c);
                        }
                    }
                });
            }
            for (usize k = 0; k < n; ++k) {
                if (!work[k].status) {
                    Error err = work[k].status.error();
                    err.context = e.path;
                    return std::unexpected(std::move(err));
                }
                const RawKey key{work[k].rawHash, static_cast<u32>(work[k].raw.size())};
                if (auto found = chunkByRaw.find(key); found != chunkByRaw.end()) {
                    e.chunks.push_back(found->second);
                    ++result.dedupedChunks;
                    continue;
                }
                PackageChunk c;
                c.offset = dataBytes;
                c.rawBytes = static_cast<u32>(work[k].raw.size());
                const bool packed = !work[k].compressed.empty();
                const std::vector<u8>& stored = packed ? work[k].compressed : work[k].raw;
                c.codec = packed ? options.codec : codec_ids::kNone;
                c.storedBytes = static_cast<u32>(stored.size());
                c.storedHash = packed ? ContentHash::of(stored) : work[k].rawHash;
                if (packed) {
                    ++result.compressedChunks;
                } else if (compressThis) {
                    ++result.storedRawChunks;
                }
                if (auto ok = out.write(stored); !ok) {
                    return std::unexpected(ok.error());
                }
                if (!checkedAdd(dataBytes, u64{c.storedBytes}, dataBytes) || dataBytes > limits.maxPackageBytes) {
                    return makeError(ErrorCode::OutOfRange, "package is larger than maxPackageBytes");
                }
                const u32 index = static_cast<u32>(chunks.size());
                chunks.push_back(c);
                chunkByRaw.emplace(key, index);
                e.chunks.push_back(index);
            }
        }
        e.contentHash = hasher.finish();
        if (!entryHashes.insert(e.contentHash).second && e.size > 0) {
            ++result.dedupedEntries;
        }
        result.rawBytes += e.size;

        const std::string virtualPath = options.virtualRoot + e.path;
        if (item->options.metadata) {
            AssetMetadata m = *item->options.metadata;
            m.contentHash = e.contentHash;
            m.fileSize = e.size;
            if (m.virtualPath.empty()) {
                m.virtualPath = virtualPath;
            }
            if (m.typeName.empty()) {
                const std::string ext = extensionOf(e.path);
                const std::string_view t = typeForExtension(ext);
                m.typeName = t.empty() ? std::string("binary") : std::string(t);
            }
            m.normalize();
            if (auto ok = validateMetadata(m, limits); !ok) {
                Error err = ok.error();
                err.context = e.path;
                return std::unexpected(std::move(err));
            }
            e.id = m.id;
            e.typeName = m.typeName;
            encodeMetadata(m, e.metadata);
        } else {
            e.id = AssetId::fromPath(virtualPath);
            const std::string_view t = typeForExtension(extensionOf(e.path));
            e.typeName = t.empty() ? std::string("binary") : std::string(t);
        }
        if (e.typeName.size() > 128) {
            return makeError(ErrorCode::InvalidArgument, "asset type name is longer than 128 bytes", e.path);
        }
        if (e.metadata.size() > detail::kMaxEntryMetadataBytes) {
            return makeError(ErrorCode::OutOfRange, "asset metadata is too large", e.path);
        }
        if (!ids.insert(e.id).second) {
            return makeError(ErrorCode::AlreadyExists, "asset id " + e.id.toString() + " appears twice", e.path);
        }
        entries.push_back(std::move(e));
    }

    // 목차
    std::vector<u8> toc;
    axiontela::ByteWriter w(toc);
    w.string(options.name);
    w.string(options.version);
    w.varU(cb);
    w.varU(options.dependencies.size());
    for (const auto& d : options.dependencies) {
        w.fixed64(d.id.value.hi);
        w.fixed64(d.id.value.lo);
        w.string(d.name);
        w.string(d.version);
    }
    w.varU(chunks.size());
    for (const auto& c : chunks) {
        w.varU(c.offset);
        w.varU(c.storedBytes);
        w.varU(c.rawBytes);
        w.u8v(c.codec);
        w.bytes(c.storedHash.bytes);
    }
    w.varU(entries.size());
    for (const auto& e : entries) {
        w.fixed64(e.id.value.hi);
        w.fixed64(e.id.value.lo);
        w.string(e.path);
        w.string(e.typeName);
        w.varU(e.size);
        w.bytes(e.contentHash.bytes);
        w.u8v(e.removed ? detail::kEntryFlagRemoved : u8{0});
        w.varU(e.chunks.size());
        for (const u32 c : e.chunks) {
            w.varU(c);
        }
        w.varU(e.metadata.size());
        w.bytes(e.metadata);
    }
    if (toc.size() > limits.maxTocBytes) {
        return makeError(ErrorCode::OutOfRange, "table of contents is larger than maxTocBytes");
    }
    if (auto ok = out.write(toc); !ok) {
        return std::unexpected(ok.error());
    }

    detail::PackageHeader h;
    h.dataOffset = kPackageHeaderBytes;
    h.dataBytes = dataBytes;
    h.tocOffset = kPackageHeaderBytes + dataBytes;
    h.tocBytes = toc.size();
    h.tocHash = ContentHash::of(toc);
    h.id = options.id ? *options.id : PackageId::fromName(options.name);
    h.kind = options.kind;
    const auto header = detail::encodeHeader(h);
    if (auto ok = out.writeAt(0, header); !ok) {
        return std::unexpected(ok.error());
    }
    if (auto ok = out.commit(); !ok) {
        return std::unexpected(ok.error());
    }

    result.file = options.output;
    result.entries = entries.size();
    result.storedBytes = dataBytes;
    PackageInfo& info = result.info;
    info.id = h.id;
    info.name = options.name;
    info.version = options.version;
    info.kind = options.kind;
    info.chunkBytes = cb;
    info.dependencies = options.dependencies;
    info.dataBytes = dataBytes;
    info.tocBytes = toc.size();
    info.fileBytes = kPackageHeaderBytes + dataBytes + toc.size();
    info.tocHash = h.tocHash;
    return result;
}

} // namespace thesoryta
