#include <thesoryta/package/Package.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <set>

#include <axiontela/io/FileIo.hpp>
#include <axiontela/serialization/ByteStream.hpp>
#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/core/Checked.hpp>
#include <thesoryta/vfs/LocalFileProvider.hpp>
#include <thesoryta/vfs/VirtualPath.hpp>

#include "PackageFormat.hpp"

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

std::string_view packageKindName(PackageKind k) noexcept {
    switch (k) {
    case PackageKind::Base:
        return "base";
    case PackageKind::Patch:
        return "patch";
    case PackageKind::Dlc:
        return "dlc";
    }
    return "unknown";
}

Result<std::shared_ptr<PackageReader>> PackageReader::open(const std::filesystem::path& file) {
    return open(file, Options{});
}

Result<std::shared_ptr<PackageReader>> PackageReader::open(const std::filesystem::path& file, Options options) {
    auto f = RandomAccessFile::open(file);
    if (!f) {
        return std::unexpected(f.error());
    }
    if (!options.codecs) {
        options.codecs = std::make_shared<const CompressionRegistry>(CompressionRegistry::withBuiltins());
    }
    auto reader = std::make_shared<PackageReader>(std::move(*f), std::move(options));
    if (auto ok = reader->parse(); !ok) {
        Error e = ok.error();
        if (e.context.empty()) {
            e.context = axiontela::io::displayPath(file);
        }
        return std::unexpected(std::move(e));
    }
    return reader;
}

Result<void> PackageReader::parse() {
    const auto& limits = m_options.limits;
    const u64 fileBytes = m_file.size();
    auto bad = [](std::string msg) { return makeError(ErrorCode::ValidationFailed, "package: " + std::move(msg)); };
    if (fileBytes < kPackageHeaderBytes) {
        return bad("file is smaller than the header");
    }
    if (fileBytes > limits.maxPackageBytes) {
        return makeError(ErrorCode::OutOfRange, "package: file is larger than maxPackageBytes");
    }
    std::array<u8, kPackageHeaderBytes> raw{};
    if (auto ok = readExact(m_file, 0, raw); !ok) {
        return ok;
    }
    auto header = detail::decodeHeader(raw);
    if (!header) {
        return std::unexpected(header.error());
    }
    const auto& h = *header;
    u64 dataEnd = 0;
    u64 tocEnd = 0;
    if (h.dataOffset != kPackageHeaderBytes || !checkedAdd(h.dataOffset, h.dataBytes, dataEnd) || dataEnd != h.tocOffset ||
        !checkedAdd(h.tocOffset, h.tocBytes, tocEnd) || tocEnd != fileBytes) {
        return bad("header offsets do not describe the file (truncated or corrupted)");
    }
    if (h.tocBytes > limits.maxTocBytes) {
        return makeError(ErrorCode::OutOfRange, "package: table of contents is larger than maxTocBytes");
    }
    std::vector<u8> toc(static_cast<usize>(h.tocBytes));
    if (auto ok = readExact(m_file, h.tocOffset, toc); !ok) {
        return ok;
    }
    m_info.tocHash = ContentHash::of(toc);
    if (m_info.tocHash != h.tocHash) {
        return bad("table of contents checksum mismatch");
    }
    m_info.id = h.id;
    m_info.kind = h.kind;
    m_info.formatMajor = h.major;
    m_info.formatMinor = h.minor;
    m_info.fileBytes = fileBytes;
    m_info.dataBytes = h.dataBytes;
    m_info.tocBytes = h.tocBytes;
    m_dataOffset = h.dataOffset;

    axiontela::ByteReader r(toc);
    m_info.name = r.string(256);
    m_info.version = r.string(64);
    const u64 chunkBytes = r.varU();
    if (r.error() || chunkBytes < detail::kMinChunkBytes || chunkBytes > limits.maxChunkBytes) {
        return bad("chunk size is out of range");
    }
    m_info.chunkBytes = static_cast<u32>(chunkBytes);
    const u64 depCount = r.varU();
    if (r.error() || depCount > 4096 || depCount > r.remaining()) {
        return bad("dependency count is out of range");
    }
    for (u64 i = 0; i < depCount; ++i) {
        PackageDependency d;
        const u64 hi = r.fixed64();
        const u64 lo = r.fixed64();
        d.id = PackageId{Id128<PackageIdTag>::fromParts(hi, lo)};
        d.name = r.string(256);
        d.version = r.string(64);
        m_info.dependencies.push_back(std::move(d));
    }
    const u64 chunkCount = r.varU();
    if (r.error() || chunkCount > r.remaining() / detail::kMinChunkRecordBytes) {
        return bad("chunk count is out of range");
    }
    m_chunks.reserve(static_cast<usize>(chunkCount));
    for (u64 i = 0; i < chunkCount; ++i) {
        PackageChunk c;
        c.offset = r.varU();
        const u64 stored = r.varU();
        const u64 rawBytes = r.varU();
        c.codec = r.u8v();
        const u8* hp = r.take(32);
        if (r.error() || hp == nullptr) {
            return bad("chunk table is truncated");
        }
        std::memcpy(c.storedHash.bytes.data(), hp, 32);
        if (rawBytes == 0 || rawBytes > chunkBytes) {
            return bad("chunk " + std::to_string(i) + " raw size is out of range");
        }
        if (stored == 0 || stored > detail::maxStoredFor(rawBytes)) {
            return bad("chunk " + std::to_string(i) + " stored size is out of range");
        }
        if (c.codec == codec_ids::kNone && stored != rawBytes) {
            return bad("chunk " + std::to_string(i) + " is uncompressed but sizes differ");
        }
        if (!rangeWithin(c.offset, stored, h.dataBytes)) {
            return bad("chunk " + std::to_string(i) + " lies outside the data area");
        }
        c.storedBytes = static_cast<u32>(stored);
        c.rawBytes = static_cast<u32>(rawBytes);
        m_chunks.push_back(c);
    }
    const u64 entryCount = r.varU();
    if (r.error() || entryCount > limits.maxEntries || entryCount > r.remaining() / detail::kMinEntryRecordBytes) {
        return bad("entry count is out of range");
    }
    m_entries.reserve(static_cast<usize>(entryCount));
    std::vector<u8> referenced(m_chunks.size(), 0);
    for (u64 i = 0; i < entryCount; ++i) {
        PackageEntry e;
        const u64 hi = r.fixed64();
        const u64 lo = r.fixed64();
        e.id = AssetId::fromParts(hi, lo);
        e.path = r.string(limits.maxPathBytes);
        e.typeName = r.string(128);
        e.size = r.varU();
        const u8* hp = r.take(32);
        const u8 flags = r.u8v();
        const u64 n = r.varU();
        if (r.error() || hp == nullptr || n > r.remaining()) {
            return bad("entry table is truncated");
        }
        std::memcpy(e.contentHash.bytes.data(), hp, 32);
        const std::string ctx = "entry '" + e.path + "'";
        if ((flags & ~detail::kEntryFlagRemoved) != 0) {
            return bad(ctx + " has unknown flags");
        }
        e.removed = (flags & detail::kEntryFlagRemoved) != 0;
        if (!e.id.valid()) {
            return bad(ctx + " has a nil id");
        }
        auto norm = normalizeRelativePath(e.path, limits);
        if (!norm || *norm != e.path || e.path.empty()) {
            return bad(ctx + " has an unsafe or non-normalized path");
        }
        if (!m_entries.empty() && !(m_entries.back().path < e.path)) {
            return bad(ctx + " is out of order or duplicated");
        }
        if (e.size > limits.maxDecompressedBytes) {
            return makeError(ErrorCode::OutOfRange, "package: " + ctx + " is larger than maxDecompressedBytes");
        }
        const u64 expectedChunks = (e.size + chunkBytes - 1) / chunkBytes;
        if (e.removed ? (e.size != 0 || n != 0) : n != expectedChunks) {
            return bad(ctx + " chunk count does not match its size");
        }
        e.chunks.reserve(static_cast<usize>(n));
        for (u64 k = 0; k < n; ++k) {
            const u64 idx = r.varU();
            if (r.error() || idx >= m_chunks.size()) {
                return bad(ctx + " references a chunk that does not exist");
            }
            const u64 want = k + 1 < n ? chunkBytes : e.size - (n - 1) * chunkBytes;
            if (m_chunks[static_cast<usize>(idx)].rawBytes != want) {
                return bad(ctx + " chunk sizes do not add up to the entry size");
            }
            referenced[static_cast<usize>(idx)] = 1;
            e.chunks.push_back(static_cast<u32>(idx));
        }
        const u64 metaLen = r.varU();
        if (r.error() || metaLen > detail::kMaxEntryMetadataBytes || metaLen > r.remaining()) {
            return bad(ctx + " metadata is out of range");
        }
        if (metaLen > 0) {
            const u8* mp = r.take(static_cast<usize>(metaLen));
            e.metadata.assign(mp, mp + metaLen);
        }
        m_entries.push_back(std::move(e));
    }
    if (r.error() || !r.atEnd()) {
        return bad("table of contents has trailing or missing bytes");
    }
    for (usize i = 0; i < referenced.size(); ++i) {
        if (referenced[i] == 0) {
            return bad("chunk " + std::to_string(i) + " is not referenced by any entry");
        }
    }
    m_byPath.reserve(m_entries.size());
    m_byId.reserve(m_entries.size());
    for (usize i = 0; i < m_entries.size(); ++i) {
        m_byPath.emplace(m_entries[i].path, i);
        if (!m_byId.emplace(m_entries[i].id, i).second) {
            return bad("asset id " + m_entries[i].id.toString() + " appears twice");
        }
    }
    return {};
}

const PackageEntry* PackageReader::find(std::string_view path) const {
    const auto it = m_byPath.find(path);
    return it == m_byPath.end() ? nullptr : &m_entries[it->second];
}

const PackageEntry* PackageReader::find(AssetId id) const {
    const auto it = m_byId.find(id);
    return it == m_byId.end() ? nullptr : &m_entries[it->second];
}

bool PackageReader::isDirectory(std::string_view path) const {
    if (path.empty()) {
        return true;
    }
    const std::string prefix = std::string(path) + "/";
    const auto it = std::lower_bound(m_entries.begin(), m_entries.end(), prefix,
                                     [](const PackageEntry& e, const std::string& p) { return e.path < p; });
    return it != m_entries.end() && it->path.starts_with(prefix);
}

std::vector<std::pair<std::string, const PackageEntry*>> PackageReader::listDirectory(std::string_view path) const {
    std::vector<std::pair<std::string, const PackageEntry*>> out;
    const std::string prefix = path.empty() ? std::string{} : std::string(path) + "/";
    auto it = std::lower_bound(m_entries.begin(), m_entries.end(), prefix,
                               [](const PackageEntry& e, const std::string& p) { return e.path < p; });
    std::set<std::string, std::less<>> dirs;
    for (; it != m_entries.end() && it->path.starts_with(prefix); ++it) {
        if (it->removed) {
            continue;
        }
        const std::string_view rest = std::string_view(it->path).substr(prefix.size());
        const usize slash = rest.find('/');
        if (slash == std::string_view::npos) {
            out.emplace_back(std::string(rest), &*it);
        } else {
            dirs.emplace(rest.substr(0, slash));
        }
    }
    for (const auto& d : dirs) {
        out.emplace_back(d, nullptr);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

std::vector<std::string> PackageReader::listRemovedInDirectory(std::string_view path) const {
    std::vector<std::string> out;
    const std::string prefix = path.empty() ? std::string{} : std::string(path) + "/";
    auto it = std::lower_bound(m_entries.begin(), m_entries.end(), prefix,
                               [](const PackageEntry& e, const std::string& p) { return e.path < p; });
    for (; it != m_entries.end() && it->path.starts_with(prefix); ++it) {
        if (!it->removed) {
            continue;
        }
        const std::string_view rest = std::string_view(it->path).substr(prefix.size());
        if (rest.find('/') == std::string_view::npos) {
            out.emplace_back(rest);
        }
    }
    return out;
}

Result<void> PackageReader::readChunk(u32 index, std::span<u8> raw) const {
    const PackageChunk& c = m_chunks[index];
    if (raw.size() != c.rawBytes) {
        return makeError(ErrorCode::InvalidArgument, "chunk buffer size mismatch");
    }
    if (c.codec == codec_ids::kNone) {
        if (auto ok = readExact(m_file, m_dataOffset + c.offset, raw); !ok) {
            return ok;
        }
        if (ContentHash::of(std::span<const u8>(raw)) != c.storedHash) {
            return makeError(ErrorCode::ValidationFailed, "package: chunk " + std::to_string(index) + " checksum mismatch");
        }
        return {};
    }
    const ICompressionCodec* codec = m_options.codecs->find(c.codec);
    if (codec == nullptr) {
        return makeError(ErrorCode::Unsupported,
                         "package: chunk uses codec '" + std::string(codecName(c.codec)) + "' (id " +
                             std::to_string(c.codec) + ") which is not registered");
    }
    std::vector<u8> stored(c.storedBytes);
    if (auto ok = readExact(m_file, m_dataOffset + c.offset, stored); !ok) {
        return ok;
    }
    if (ContentHash::of(stored) != c.storedHash) {
        return makeError(ErrorCode::ValidationFailed, "package: chunk " + std::to_string(index) + " checksum mismatch");
    }
    if (auto ok = codec->decompress(stored, raw); !ok) {
        Error e = ok.error();
        e.code = ErrorCode::ValidationFailed;
        e.message = "package: chunk " + std::to_string(index) + " does not decompress: " + e.message;
        return std::unexpected(std::move(e));
    }
    return {};
}

Result<std::vector<u8>> PackageReader::read(const PackageEntry& entry) const {
    bool compressed = false;
    for (const u32 idx : entry.chunks) {
        compressed = compressed || m_chunks[idx].codec != codec_ids::kNone;
    }
    return readEntry(entry, compressed);
}

Result<std::vector<u8>> PackageReader::readParallel(const PackageEntry& entry, axiontela::JobSystem* jobs) const {
    if (entry.removed) {
        return makeError(ErrorCode::NotFound, "package: entry is a removal marker", entry.path);
    }
    if (jobs == nullptr || jobs->workerCount() == 0 || entry.chunks.size() < 2) {
        return read(entry);
    }
    bool compressed = false;
    std::vector<u64> offsets(entry.chunks.size());
    u64 at = 0;
    for (usize i = 0; i < entry.chunks.size(); ++i) {
        const u32 idx = entry.chunks[i];
        offsets[i] = at;
        at += m_chunks[idx].rawBytes;
        compressed = compressed || m_chunks[idx].codec != codec_ids::kNone;
    }
    std::vector<u8> out(static_cast<usize>(entry.size));
    std::mutex errMutex;
    std::optional<Error> firstErr;
    axiontela::parallelFor(jobs, entry.chunks.size(), 1, [&](usize b, usize e) {
        for (usize i = b; i < e; ++i) {
            {
                std::lock_guard lock(errMutex);
                if (firstErr) {
                    return;
                }
            }
            const u32 idx = entry.chunks[i];
            const u32 n = m_chunks[idx].rawBytes;
            if (auto ok = readChunk(idx, std::span<u8>(out.data() + offsets[i], n)); !ok) {
                std::lock_guard lock(errMutex);
                if (!firstErr) {
                    Error err = ok.error();
                    err.context = entry.path;
                    firstErr = std::move(err);
                }
                return;
            }
        }
    });
    if (firstErr) {
        return std::unexpected(std::move(*firstErr));
    }
    if (compressed && ContentHash::of(out) != entry.contentHash) {
        return makeError(ErrorCode::ValidationFailed, "package: content hash mismatch", entry.path);
    }
    return out;
}

Result<std::vector<u8>> PackageReader::readEntry(const PackageEntry& entry, bool checkContent) const {
    if (entry.removed) {
        return makeError(ErrorCode::NotFound, "package: entry is a removal marker", entry.path);
    }
    std::vector<u8> out(static_cast<usize>(entry.size));
    u64 at = 0;
    for (const u32 idx : entry.chunks) {
        const u32 n = m_chunks[idx].rawBytes;
        if (auto ok = readChunk(idx, std::span<u8>(out.data() + at, n)); !ok) {
            Error e = ok.error();
            e.context = entry.path;
            return std::unexpected(std::move(e));
        }
        at += n;
    }
    if (checkContent && ContentHash::of(out) != entry.contentHash) {
        return makeError(ErrorCode::ValidationFailed, "package: content hash mismatch", entry.path);
    }
    return out;
}

Result<std::shared_ptr<const std::vector<u8>>> PackageReader::cachedChunk(u32 index) const {
    if (m_options.chunkCacheBytes > 0) {
        std::lock_guard lock(m_cacheMutex);
        if (auto it = m_cacheIndex.find(index); it != m_cacheIndex.end()) {
            m_cacheLru.splice(m_cacheLru.begin(), m_cacheLru, it->second);
            return it->second->second;
        }
    }
    auto raw = std::make_shared<std::vector<u8>>(m_chunks[index].rawBytes);
    if (auto ok = readChunk(index, *raw); !ok) {
        return std::unexpected(ok.error());
    }
    if (m_options.chunkCacheBytes >= raw->size()) {
        std::lock_guard lock(m_cacheMutex);
        if (!m_cacheIndex.contains(index)) {
            m_cacheLru.emplace_front(index, raw);
            m_cacheIndex.emplace(index, m_cacheLru.begin());
            m_cacheBytes += raw->size();
            while (m_cacheBytes > m_options.chunkCacheBytes && !m_cacheLru.empty()) {
                m_cacheBytes -= m_cacheLru.back().second->size();
                m_cacheIndex.erase(m_cacheLru.back().first);
                m_cacheLru.pop_back();
            }
        }
    }
    return std::shared_ptr<const std::vector<u8>>(std::move(raw));
}

Result<std::vector<u8>> PackageReader::read(std::string_view path) const {
    const PackageEntry* e = find(path);
    if (e == nullptr) {
        return makeError(ErrorCode::NotFound, "package: no such entry", std::string(path));
    }
    return read(*e);
}

Result<usize> PackageReader::readRange(const PackageEntry& entry, u64 offset, std::span<u8> dst) const {
    if (entry.removed) {
        return makeError(ErrorCode::NotFound, "package: entry is a removal marker", entry.path);
    }
    if (offset > entry.size) {
        return makeError(ErrorCode::OutOfRange, "package: read offset is past the end of the entry", entry.path);
    }
    const usize want = static_cast<usize>(std::min<u64>(dst.size(), entry.size - offset));
    const u64 cb = m_info.chunkBytes;
    usize done = 0;
    while (done < want) {
        const u64 pos = offset + done;
        const usize k = static_cast<usize>(pos / cb);
        const u32 idx = entry.chunks[k];
        const u64 inChunk = pos - static_cast<u64>(k) * cb;
        const u32 rawBytes = m_chunks[idx].rawBytes;
        const usize take = static_cast<usize>(std::min<u64>(rawBytes - inChunk, want - done));
        if (inChunk == 0 && take == rawBytes) {
            // 청크 전체가 들어간다 — 바로 받는다
            if (auto ok = readChunk(idx, dst.subspan(done, take)); !ok) {
                return std::unexpected(ok.error());
            }
        } else {
            auto chunk = cachedChunk(idx); // 같은 청크의 다음 작은 읽기는 다시 풀지 않는다
            if (!chunk) {
                return std::unexpected(chunk.error());
            }
            std::memcpy(dst.data() + done, (*chunk)->data() + inChunk, take);
        }
        done += take;
    }
    return want;
}

Result<std::optional<AssetMetadata>> PackageReader::metadata(const PackageEntry& entry) const {
    if (entry.metadata.empty()) {
        return std::optional<AssetMetadata>{};
    }
    auto m = decodeMetadata(entry.metadata, m_options.limits);
    if (!m) {
        Error e = m.error();
        e.context = entry.path;
        return std::unexpected(std::move(e));
    }
    return std::optional<AssetMetadata>(std::move(*m));
}

PackageVerifyReport PackageReader::verify(axiontela::JobSystem* jobs) const {
    PackageVerifyReport report;
    std::mutex mutex;
    std::vector<u8> chunkSeen(m_chunks.size(), 0);
    axiontela::parallelFor(jobs, m_entries.size(), 4, [&](usize begin, usize end) {
        for (usize i = begin; i < end; ++i) {
            const PackageEntry& e = m_entries[i];
            if (e.removed) {
                continue;
            }
            auto bytes = readEntry(e, true);
            std::lock_guard lock(mutex);
            ++report.entriesChecked;
            if (!bytes) {
                report.problems.push_back(e.path + ": " + bytes.error().message);
                continue;
            }
            report.bytesChecked += bytes->size();
            for (const u32 c : e.chunks) {
                if (chunkSeen[c] == 0) {
                    chunkSeen[c] = 1;
                    ++report.chunksChecked;
                }
            }
            if (!e.metadata.empty()) {
                auto m = decodeMetadata(e.metadata, m_options.limits);
                if (!m) {
                    report.problems.push_back(e.path + ": metadata: " + m.error().message);
                } else if (m->id != e.id) {
                    report.problems.push_back(e.path + ": metadata id differs from the entry id");
                }
            }
        }
    });
    std::sort(report.problems.begin(), report.problems.end());
    return report;
}

Result<usize> PackageReader::extractAll(const std::filesystem::path& dir) const {
    LocalFileProviderOptions o;
    o.readOnly = false;
    o.createRoot = true;
    o.limits = m_options.limits;
    auto out = LocalFileProvider::create(dir, o);
    if (!out) {
        return std::unexpected(out.error());
    }
    usize n = 0;
    for (const auto& e : m_entries) {
        if (e.removed) {
            continue;
        }
        auto bytes = read(e);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (auto ok = (*out)->write(e.path, *bytes); !ok) {
            return std::unexpected(ok.error());
        }
        ++n;
    }
    return n;
}

PackageDiff diffPackages(const PackageReader& base, const PackageReader& next) {
    PackageDiff d;
    for (const auto& e : next.entries()) {
        if (e.removed) {
            continue;
        }
        const PackageEntry* b = base.find(e.path);
        if (b == nullptr || b->removed) {
            d.added.push_back(e.path);
        } else if (b->contentHash != e.contentHash) {
            d.changed.push_back(e.path);
        } else {
            d.unchanged.push_back(e.path);
        }
    }
    for (const auto& e : base.entries()) {
        const PackageEntry* n = next.find(e.path);
        if (!e.removed && (n == nullptr || n->removed)) {
            d.removed.push_back(e.path);
        }
    }
    std::set<ContentHash> baseChunks;
    for (const auto& c : base.chunks()) {
        baseChunks.insert(c.storedHash);
    }
    for (const auto& c : next.chunks()) {
        if (baseChunks.contains(c.storedHash)) {
            d.reusedChunkBytes += c.storedBytes;
        } else {
            d.newChunkBytes += c.storedBytes;
        }
    }
    return d;
}

} // namespace thesoryta
