#pragma once
// 시험 전용: .tpack 바이트를 직접 만든다 (빌더가 절대 만들지 않는 악의적 · 깨진 패키지를 만들기 위해).
// 목차 SHA-256 은 맞춰 준다 — 체크섬이 아니라 구조 검증이 거절하는지를 본다.
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <axiontela/serialization/ByteStream.hpp>

#include <thesoryta/core/ContentHash.hpp>
#include <thesoryta/core/Ids.hpp>

namespace thesoryta::test {

struct ForgeChunk {
    u64 offset = 0;
    u64 stored = 0;
    u64 raw = 0;
    u8 codec = 0;
    std::array<u8, 32> hash{};
};

struct ForgeEntry {
    u64 hi = 1;
    u64 lo = 1;
    std::string path = "a";
    std::string type = "binary";
    u64 size = 0;
    std::array<u8, 32> hash{};
    u8 flags = 0;
    std::vector<u64> chunks;
    std::vector<u8> metadata;
};

struct Forge {
    std::vector<u8> data;
    u64 chunkBytes = 1024;
    std::vector<ForgeChunk> chunks;
    std::vector<ForgeEntry> entries;
    u64 entryCountOverride = 0; // 0 이 아니면 이 개수를 쓴다 (레코드는 entries 만큼)
    u64 chunkCountOverride = 0;
    std::vector<u8> trailing;
    u16 major = 1;
    u16 minor = 0;
    u32 flags = 0;
    u32 kind = 0;
    i64 tocOffsetDelta = 0;

    // 데이터를 붙이고 그 청크를 (무압축, 올바른 해시로) 등록한다. 청크 색인
    u64 addRawChunk(const std::vector<u8>& raw) {
        ForgeChunk c;
        c.offset = data.size();
        c.stored = raw.size();
        c.raw = raw.size();
        c.hash = ContentHash::of(raw).bytes;
        data.insert(data.end(), raw.begin(), raw.end());
        chunks.push_back(c);
        return chunks.size() - 1;
    }

    [[nodiscard]] std::vector<u8> bytes() const {
        std::vector<u8> toc;
        axiontela::ByteWriter w(toc);
        w.string("forged");
        w.string("1");
        w.varU(chunkBytes);
        w.varU(0);
        w.varU(chunkCountOverride != 0 ? chunkCountOverride : chunks.size());
        for (const auto& c : chunks) {
            w.varU(c.offset);
            w.varU(c.stored);
            w.varU(c.raw);
            w.u8v(c.codec);
            w.bytes(c.hash);
        }
        w.varU(entryCountOverride != 0 ? entryCountOverride : entries.size());
        for (const auto& e : entries) {
            w.fixed64(e.hi);
            w.fixed64(e.lo);
            w.string(e.path);
            w.string(e.type);
            w.varU(e.size);
            w.bytes(e.hash);
            w.u8v(e.flags);
            w.varU(e.chunks.size());
            for (const u64 c : e.chunks) {
                w.varU(c);
            }
            w.varU(e.metadata.size());
            w.bytes(e.metadata);
        }
        w.bytes(trailing);

        std::vector<u8> out(128, 0);
        const char magic[8] = {'T', 'P', 'A', 'C', 'K', 0, '\r', '\n'};
        std::memcpy(out.data(), magic, 8);
        auto put = [&](usize at, u64 v, int n) {
            for (int i = 0; i < n; ++i) {
                out[at + static_cast<usize>(i)] = static_cast<u8>(v >> (8 * i));
            }
        };
        put(8, major, 2);
        put(10, minor, 2);
        put(12, 128, 4);
        put(16, static_cast<u64>(static_cast<i64>(128 + data.size()) + tocOffsetDelta), 8);
        put(24, toc.size(), 8);
        const auto h = ContentHash::of(toc);
        std::memcpy(&out[32], h.bytes.data(), 32);
        put(64, 7, 8);
        put(72, 9, 8);
        put(80, flags, 4);
        put(84, kind, 4);
        put(88, 128, 8);
        put(96, data.size(), 8);
        out.insert(out.end(), data.begin(), data.end());
        out.insert(out.end(), toc.begin(), toc.end());
        return out;
    }

    void write(const std::filesystem::path& p) const {
        const auto b = bytes();
        std::ofstream o(p, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    }
};

// 올바른 엔트리 하나 (raw 바이트로)
inline ForgeEntry entryFor(Forge& f, std::string path, const std::vector<u8>& raw) {
    ForgeEntry e;
    e.path = std::move(path);
    e.size = raw.size();
    e.hash = ContentHash::of(raw).bytes;
    for (usize at = 0; at < raw.size(); at += f.chunkBytes) {
        const usize n = std::min<usize>(f.chunkBytes, raw.size() - at);
        e.chunks.push_back(f.addRawChunk(std::vector<u8>(raw.begin() + static_cast<std::ptrdiff_t>(at),
                                                         raw.begin() + static_cast<std::ptrdiff_t>(at + n))));
    }
    return e;
}

} // namespace thesoryta::test
