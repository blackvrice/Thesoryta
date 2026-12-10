// 악의적 · 깨진 패키지 — 열기가 거절하거나, 열려도 읽기가 안전하게 실패해야 한다 (충돌 · 과할당 · 범위 밖 읽기 없음)
#include <doctest/doctest.h>

#include <thesoryta/package/Package.hpp>

#include "support/PackageForge.hpp"
#include "support/RleCodec.hpp"
#include "support/TempDir.hpp"

using namespace thesoryta;
using namespace thesoryta::test;

namespace {

std::vector<u8> bytesN(usize n, u8 v) {
    return std::vector<u8>(n, v);
}

Result<std::shared_ptr<PackageReader>> openForged(const TempDir& dir, const Forge& f, PackageReader::Options o = {}) {
    f.write(dir / "f.tpack");
    return PackageReader::open(dir / "f.tpack", std::move(o));
}

} // namespace

TEST_CASE("security: the forge itself produces a valid package") {
    TempDir dir;
    Forge f;
    f.entries.push_back(entryFor(f, "ok.bin", bytesN(3000, 5)));
    auto r = openForged(dir, f);
    REQUIRE(r);
    CHECK(*(*r)->read("ok.bin") == bytesN(3000, 5));
}

TEST_CASE("security: structural attacks are rejected at open") {
    TempDir dir;
    auto base = [] {
        Forge f;
        f.entries.push_back(entryFor(f, "a.bin", std::vector<u8>(2000, 1)));
        return f;
    };

    SUBCASE("path traversal") {
        for (const char* p : {"../evil", "a/../../evil", "/abs", "C:/win", "a\\..\\..\\b", "con", "a/./b", ""}) {
            Forge f = base();
            f.entries[0].path = p;
            CHECK_MESSAGE(!openForged(dir, f), p);
        }
    }
    SUBCASE("chunk outside data area") {
        Forge f = base();
        f.chunks[1].offset = 1'000'000;
        CHECK(!openForged(dir, f));
    }
    SUBCASE("chunk offset overflow") {
        Forge f = base();
        f.chunks[0].offset = ~u64{0} - 10;
        CHECK(!openForged(dir, f));
    }
    SUBCASE("raw chunk larger than chunkBytes (decompression bomb shape)") {
        Forge f = base();
        f.chunks[0].raw = 1u << 30;
        f.chunks[0].codec = kRleCodecId;
        CHECK(!openForged(dir, f, {.codecs = codecsWithRle()}));
    }
    SUBCASE("entry size does not match chunks") {
        Forge f = base();
        f.entries[0].size = 5000;
        CHECK(!openForged(dir, f));
    }
    SUBCASE("entry claims enormous size") {
        Forge f = base();
        f.entries[0].size = u64{1} << 50;
        CHECK(!openForged(dir, f));
    }
    SUBCASE("chunk index out of range") {
        Forge f = base();
        f.entries[0].chunks[1] = 99;
        CHECK(!openForged(dir, f));
    }
    SUBCASE("huge counts with no records (allocation attack)") {
        Forge f = base();
        f.entryCountOverride = u64{1} << 40;
        CHECK(!openForged(dir, f));
        Forge g = base();
        g.chunkCountOverride = u64{1} << 40;
        CHECK(!openForged(dir, g));
    }
    SUBCASE("trailing bytes in TOC") {
        Forge f = base();
        f.trailing = {0, 0, 0};
        CHECK(!openForged(dir, f));
    }
    SUBCASE("duplicate paths and ids") {
        Forge f = base();
        f.entries.push_back(f.entries[0]);
        f.entries[1].lo = 2;
        CHECK(!openForged(dir, f));
        Forge g = base();
        g.entries.push_back(entryFor(g, "b.bin", bytesN(10, 2)));
        g.entries[1].hi = g.entries[0].hi;
        g.entries[1].lo = g.entries[0].lo;
        CHECK(!openForged(dir, g));
    }
    SUBCASE("unreferenced chunk") {
        Forge f = base();
        (void)f.addRawChunk(bytesN(10, 9));
        CHECK(!openForged(dir, f));
    }
    SUBCASE("nil id, unknown entry flags, unknown header flags, kind, version") {
        Forge f = base();
        f.entries[0].hi = 0;
        f.entries[0].lo = 0;
        CHECK(!openForged(dir, f));
        f = base();
        f.entries[0].flags = 0x80;
        CHECK(!openForged(dir, f));
        f = base();
        f.flags = 0x10;
        CHECK(!openForged(dir, f));
        f = base();
        f.kind = 9;
        CHECK(!openForged(dir, f));
        f = base();
        f.minor = 7;
        CHECK(openForged(dir, f).error().code == ErrorCode::VersionMismatch);
    }
    SUBCASE("header offsets disagree with the file") {
        Forge f = base();
        f.tocOffsetDelta = -1;
        CHECK(!openForged(dir, f));
    }
    SUBCASE("chunk size below minimum") {
        Forge f;
        f.chunkBytes = 16;
        f.entries.push_back(entryFor(f, "x", bytesN(10, 1)));
        CHECK(!openForged(dir, f));
    }
    SUBCASE("metadata blob that is not metadata") {
        Forge f = base();
        f.entries[0].metadata = {1, 2, 3, 4};
        auto r = openForged(dir, f);
        REQUIRE(r); // 메타데이터는 읽을 때 검사
        CHECK(!(*r)->metadata((*r)->entries()[0]));
        CHECK(!(*r)->verify().ok());
    }
}

TEST_CASE("security: lying compressed chunks fail on read, not crash") {
    TempDir dir;
    auto codecs = codecsWithRle();
    SUBCASE("rle output too long") {
        Forge f;
        // (255, x) = 255 바이트를 내지만 raw 는 100 이라고 주장
        std::vector<u8> stored = {255, 7};
        ForgeChunk c;
        c.offset = 0;
        c.stored = stored.size();
        c.raw = 100;
        c.codec = kRleCodecId;
        c.hash = ContentHash::of(stored).bytes;
        f.data = stored;
        f.chunks.push_back(c);
        ForgeEntry e;
        e.path = "bomb";
        e.size = 100;
        e.hash = ContentHash::of(std::vector<u8>(100, 7)).bytes;
        e.chunks = {0};
        f.entries.push_back(e);
        auto r = openForged(dir, f, {.codecs = codecs});
        REQUIRE(r);
        auto bytes = (*r)->read("bomb");
        REQUIRE(!bytes);
        CHECK(bytes.error().code == ErrorCode::ValidationFailed);
    }
    SUBCASE("content hash lies") {
        // 무압축 청크는 청크 해시가 바이트를 덮는다 — read 는 내용 해시를 다시 재지 않고, verify 가 어긋남을 찾는다
        Forge f;
        auto e = entryFor(f, "x", bytesN(100, 1));
        e.hash[0] ^= 1;
        f.entries.push_back(e);
        auto r = openForged(dir, f);
        REQUIRE(r);
        CHECK((*r)->read("x"));
        CHECK(!(*r)->verify().ok());
    }
    SUBCASE("content hash lies on a compressed entry") {
        Forge f;
        std::vector<u8> stored = {100, 1};
        ForgeChunk c;
        c.stored = stored.size();
        c.raw = 100;
        c.codec = kRleCodecId;
        c.hash = ContentHash::of(stored).bytes;
        f.data = stored;
        f.chunks.push_back(c);
        ForgeEntry e;
        e.path = "x";
        e.size = 100;
        e.hash = ContentHash::of(bytesN(100, 2)).bytes; // 풀면 1 이 100 개 — 다르다
        e.chunks = {0};
        f.entries.push_back(e);
        auto r = openForged(dir, f, {.codecs = codecs});
        REQUIRE(r);
        CHECK((*r)->read("x").error().code == ErrorCode::ValidationFailed);
    }
    SUBCASE("removed entry with data") {
        Forge f;
        auto e = entryFor(f, "x", bytesN(100, 1));
        e.flags = 1;
        f.entries.push_back(e);
        CHECK(!openForged(dir, f));
    }
}

TEST_CASE("security: limits are enforced") {
    TempDir dir;
    PackageBuilder b;
    REQUIRE(b.addBytes("a", bytesN(5000, 1)));
    REQUIRE(b.build({.output = dir / "p.tpack", .chunkBytes = 1024}));
    SecurityLimits tight;
    tight.maxDecompressedBytes = 4000;
    CHECK(PackageReader::open(dir / "p.tpack", {.limits = tight}).error().code == ErrorCode::OutOfRange);
    tight = {};
    tight.maxTocBytes = 8;
    CHECK(!PackageReader::open(dir / "p.tpack", {.limits = tight}));
    tight = {};
    tight.maxPackageBytes = 100;
    CHECK(!PackageReader::open(dir / "p.tpack", {.limits = tight}));
    tight = {};
    tight.maxEntries = 0;
    CHECK(!PackageReader::open(dir / "p.tpack", {.limits = tight}));
}
