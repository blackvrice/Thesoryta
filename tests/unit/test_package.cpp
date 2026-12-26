#include <doctest/doctest.h>

#include <algorithm>
#include <fstream>

#include <axiontela/io/FileIo.hpp>
#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/package/Package.hpp>
#include <thesoryta/package/PackageFileProvider.hpp>
#include <thesoryta/registry/Metadata.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>

#include "support/RleCodec.hpp"
#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::TempDir;

namespace {

std::vector<u8> pattern(usize n, u32 seed) {
    std::vector<u8> v(n);
    u32 x = seed * 2654435761u + 1;
    for (auto& b : v) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b = static_cast<u8>(x);
    }
    return v;
}

std::vector<u8> fileBytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void writeBytes(const std::filesystem::path& p, const std::vector<u8>& b) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

} // namespace

TEST_CASE("package: build and read back, multi-chunk, empty entry") {
    TempDir dir;
    PackageBuilder b;
    const auto big = pattern(10'000, 1);
    REQUIRE(b.addBytes("data/big.bin", big));
    REQUIRE(b.addBytes("empty.txt", {}));
    REQUIRE(b.addBytes("a\\b/../c.txt", std::vector<u8>{'h', 'i'})); // 정규화 → a/c.txt
    auto built = b.build({.output = dir / "p.tpack", .name = "base", .version = "1.0.0", .chunkBytes = 1024});
    REQUIRE(built);
    CHECK(built->entries == 3);
    CHECK(built->rawBytes == 10'002);
    CHECK(built->info.fileBytes == std::filesystem::file_size(dir / "p.tpack"));

    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    const auto& r = **pack;
    CHECK(r.info().name == "base");
    CHECK(r.info().version == "1.0.0");
    CHECK(r.info().id == PackageId::fromName("base"));
    CHECK(r.entries().size() == 3);
    CHECK(r.entries()[0].path == "a/c.txt"); // 경로 순
    const PackageEntry* e = r.find("data/big.bin");
    REQUIRE(e != nullptr);
    CHECK(e->chunks.size() == 10);
    CHECK(e->id == AssetId::fromPath("assets://data/big.bin"));
    CHECK(r.find(e->id) == e);
    auto bytes = r.read(*e);
    REQUIRE(bytes);
    CHECK(*bytes == big);
    auto empty = r.read("empty.txt");
    REQUIRE(empty);
    CHECK(empty->empty());
    CHECK(r.read("missing").error().code == ErrorCode::NotFound);
    CHECK(r.verify().ok());
}

TEST_CASE("package: readRange spans chunk boundaries") {
    TempDir dir;
    PackageBuilder b;
    const auto big = pattern(5000, 7);
    REQUIRE(b.addBytes("x.bin", big));
    REQUIRE(b.build({.output = dir / "p.tpack", .chunkBytes = 1024}));
    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    const PackageEntry& e = *(*pack)->find("x.bin");
    for (const auto& [off, len] : {std::pair<u64, usize>{0, 1024}, {1000, 100}, {1023, 2050}, {4990, 100}, {5000, 10}}) {
        std::vector<u8> dst(len);
        auto n = (*pack)->readRange(e, off, dst);
        REQUIRE(n);
        const usize expect = static_cast<usize>(std::min<u64>(len, 5000 - off));
        CHECK(*n == expect);
        CHECK(std::equal(dst.begin(), dst.begin() + static_cast<std::ptrdiff_t>(expect), big.begin() + static_cast<std::ptrdiff_t>(off)));
    }
    std::vector<u8> dst(4);
    CHECK((*pack)->readRange(e, 5001, dst).error().code == ErrorCode::OutOfRange);
}

TEST_CASE("package: small sequential reads with and without the chunk cache") {
    TempDir dir;
    PackageBuilder b;
    const auto data = pattern(20'000, 21);
    REQUIRE(b.addBytes("s.bin", data));
    REQUIRE(b.build({.output = dir / "p.tpack", .chunkBytes = 4096}));
    for (const u64 cacheBytes : {u64{0}, u64{4096}, u64{1} << 20}) {
        auto pack = PackageReader::open(dir / "p.tpack", {.chunkCacheBytes = cacheBytes});
        REQUIRE(pack);
        const PackageEntry& e = *(*pack)->find("s.bin");
        std::vector<u8> got;
        std::vector<u8> dst(333);
        for (u64 off = 0; off < e.size; off += dst.size()) {
            auto n = (*pack)->readRange(e, off, dst);
            REQUIRE(n);
            got.insert(got.end(), dst.begin(), dst.begin() + static_cast<std::ptrdiff_t>(*n));
        }
        CHECK(got == data);
    }
}

TEST_CASE("package: identical content and chunks are stored once") {
    TempDir dir;
    PackageBuilder b;
    const auto a = pattern(4096, 3);
    REQUIRE(b.addBytes("one.bin", a));
    REQUIRE(b.addBytes("two.bin", a));
    auto half = a;
    half.resize(2048); // 앞 두 청크가 one.bin 과 같다
    REQUIRE(b.addBytes("three.bin", half));
    auto built = b.build({.output = dir / "p.tpack", .chunkBytes = 1024});
    REQUIRE(built);
    CHECK(built->storedBytes == 4096);
    CHECK(built->dedupedEntries == 1);
    CHECK(built->dedupedChunks == 6);
    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    CHECK((*pack)->chunks().size() == 4);
    CHECK(*(*pack)->read("three.bin") == half);
    CHECK((*pack)->verify().ok());
}

TEST_CASE("package: deterministic output") {
    TempDir dir;
    auto make = [&](const char* name, bool reverse) {
        PackageBuilder b;
        std::vector<std::pair<std::string, std::vector<u8>>> items = {
            {"z.bin", pattern(3000, 1)}, {"a/b.bin", pattern(10, 2)}, {"m.txt", {'m'}}};
        if (reverse) {
            std::reverse(items.begin(), items.end());
        }
        for (auto& [p, v] : items) {
            REQUIRE(b.addBytes(p, v));
        }
        REQUIRE(b.build({.output = dir / name, .name = "d", .chunkBytes = 1024}));
        return fileBytes(dir / name);
    };
    CHECK(make("1.tpack", false) == make("2.tpack", true));
}

TEST_CASE("package: compression codec, savings threshold, parallel build") {
    TempDir dir;
    axiontela::JobSystem jobs(3);
    PackageBuilder b;
    std::vector<u8> zeros(20'000, 0);
    REQUIRE(b.addBytes("zeros.bin", zeros));
    const auto noise = pattern(3000, 9);
    REQUIRE(b.addBytes("noise.bin", noise)); // RLE 가 키운다 → 무압축
    REQUIRE(b.addBytes("skip.bin", std::vector<u8>(2048, 1), {.compress = false}));
    PackageBuildOptions o{.output = dir / "c.tpack", .chunkBytes = 4096, .codec = test::kRleCodecId,
                          .codecs = test::codecsWithRle(), .jobs = &jobs};
    auto built = b.build(o);
    REQUIRE(built);
    CHECK(built->compressedChunks == 2); // 4096 짜리 0 청크 넷은 하나로, 끝 3616 바이트 청크 하나
    CHECK(built->storedRawChunks == 1);  // noise
    CHECK(built->storedBytes < 6000);

    // 코덱 없이 열면 압축 청크에서 Unsupported
    auto plain = PackageReader::open(dir / "c.tpack");
    REQUIRE(plain);
    CHECK((*plain)->read("zeros.bin").error().code == ErrorCode::Unsupported);
    CHECK(*(*plain)->read("noise.bin") == noise); // 무압축 청크는 읽힌다

    auto pack = PackageReader::open(dir / "c.tpack", {.codecs = test::codecsWithRle()});
    REQUIRE(pack);
    CHECK(*(*pack)->read("zeros.bin") == zeros);
    CHECK(*(*pack)->read("skip.bin") == std::vector<u8>(2048, 1));
    CHECK((*pack)->verify(&jobs).ok());

    // 등록되지 않은 코덱으로 빌드 → 오류
    CHECK(b.build({.output = dir / "x.tpack", .codec = codec_ids::kZstd}).error().code == ErrorCode::Unsupported);
}

TEST_CASE("package: metadata, sidecars and addDirectory") {
    TempDir dir;
    dir.write("src/textures/hero.png", "\x89PNG\r\n\x1a\nfakebody");
    dir.write("src/sounds/a.wav", "RIFF....WAVE");
    dir.write("src/.git/config", "secret");
    AssetMetadata m;
    m.id = AssetId::generate();
    m.typeName = "texture";
    m.tags = {"hero", "ui"};
    dir.write("src/textures/hero.png.tmeta", writeSidecar(m));

    PackageBuilder b;
    auto n = b.addDirectory(dir / "src", "game");
    REQUIRE(n);
    CHECK(*n == 2);
    REQUIRE(b.build({.output = dir / "p.tpack"}));
    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    CHECK((*pack)->find("game/.git/config") == nullptr);
    CHECK((*pack)->find("game/textures/hero.png.tmeta") == nullptr);
    const PackageEntry* hero = (*pack)->find("game/textures/hero.png");
    REQUIRE(hero != nullptr);
    CHECK(hero->id == m.id);
    CHECK(hero->typeName == "texture");
    auto meta = (*pack)->metadata(*hero);
    REQUIRE(meta);
    REQUIRE(meta->has_value());
    CHECK((*meta)->tags == std::vector<std::string>{"hero", "ui"});
    CHECK((*meta)->contentHash == hero->contentHash);
    CHECK((*meta)->virtualPath == "assets://game/textures/hero.png");
    const PackageEntry* wav = (*pack)->find("game/sounds/a.wav");
    REQUIRE(wav != nullptr);
    CHECK(wav->metadata.empty());
    CHECK(!(*(*pack)->metadata(*wav)).has_value());

    TempDir outDir;
    auto extracted = (*pack)->extractAll(outDir.path());
    REQUIRE(extracted);
    CHECK(*extracted == 2);
    CHECK(fileBytes(outDir / "game/sounds/a.wav").size() == 12);
}

TEST_CASE("package: builder rejects bad input") {
    TempDir dir;
    PackageBuilder b;
    CHECK(!b.addBytes("../escape", {}));
    CHECK(!b.addBytes("", {}));
    CHECK(!b.addBytes("C:/x", {}));
    REQUIRE(b.addBytes("a", {}));
    REQUIRE(b.addBytes("./a", {}));
    CHECK(b.build({.output = dir / "p.tpack"}).error().code == ErrorCode::AlreadyExists);
    CHECK(!std::filesystem::exists(dir / "p.tpack"));

    PackageBuilder c;
    REQUIRE(c.addBytes("a", {}));
    REQUIRE(c.addBytes("a/b", {}));
    CHECK(c.build({.output = dir / "p.tpack"}).error().code == ErrorCode::AlreadyExists);

    PackageBuilder d;
    REQUIRE(d.addBytes("a", {}));
    CHECK(d.build({.output = dir / "p.tpack", .chunkBytes = 100}).error().code == ErrorCode::InvalidArgument);
    REQUIRE(d.addRemoval("old", AssetId::generate()));
    CHECK(d.build({.output = dir / "p.tpack"}).error().code == ErrorCode::InvalidArgument); // 삭제 표시는 Patch 만
}

TEST_CASE("package: failed build keeps the previous file") {
    TempDir dir;
    PackageBuilder good;
    REQUIRE(good.addBytes("a", std::vector<u8>{1, 2, 3}));
    REQUIRE(good.build({.output = dir / "p.tpack"}));
    const auto before = fileBytes(dir / "p.tpack");
    dir.write("source.bin", "abc");
    PackageBuilder bad;
    REQUIRE(bad.addBytes("first", std::vector<u8>{9}));
    REQUIRE(bad.addFile("second", dir / "source.bin"));
    std::filesystem::remove(dir / "source.bin"); // build 중간에 원본이 없다
    CHECK(!bad.build({.output = dir / "p.tpack"}));
    CHECK(fileBytes(dir / "p.tpack") == before);
    usize leftovers = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir.path())) {
        leftovers += e.path().filename().string().find(".tmp-") != std::string::npos ? 1u : 0u;
    }
    CHECK(leftovers == 0);
}

TEST_CASE("package: corruption is detected") {
    TempDir dir;
    PackageBuilder b;
    const auto data = pattern(3000, 5);
    REQUIRE(b.addBytes("x.bin", data));
    REQUIRE(b.build({.output = dir / "p.tpack", .chunkBytes = 1024}));
    const auto good = fileBytes(dir / "p.tpack");

    SUBCASE("data byte flipped → read fails, other chunks still readable via readRange") {
        auto bad = good;
        bad[kPackageHeaderBytes + 1500] ^= 0xFF; // 두 번째 청크
        writeBytes(dir / "p.tpack", bad);
        auto pack = PackageReader::open(dir / "p.tpack");
        REQUIRE(pack); // 목차는 멀쩡하다
        CHECK((*pack)->read("x.bin").error().code == ErrorCode::ValidationFailed);
        std::vector<u8> first(1024);
        CHECK((*pack)->readRange(*(*pack)->find("x.bin"), 0, first));
        CHECK(!(*pack)->verify().ok());
    }
    SUBCASE("toc byte flipped → open fails") {
        auto bad = good;
        bad[bad.size() - 3] ^= 0x01;
        writeBytes(dir / "p.tpack", bad);
        CHECK(PackageReader::open(dir / "p.tpack").error().code == ErrorCode::ValidationFailed);
    }
    SUBCASE("truncated → open fails") {
        auto bad = good;
        bad.resize(bad.size() - 1);
        writeBytes(dir / "p.tpack", bad);
        CHECK(!PackageReader::open(dir / "p.tpack"));
    }
    SUBCASE("bad magic / future version / signed flag") {
        auto bad = good;
        bad[0] = 'X';
        writeBytes(dir / "p.tpack", bad);
        CHECK(PackageReader::open(dir / "p.tpack").error().code == ErrorCode::ParseError);
        bad = good;
        bad[8] = 2;
        writeBytes(dir / "p.tpack", bad);
        CHECK(PackageReader::open(dir / "p.tpack").error().code == ErrorCode::VersionMismatch);
        bad = good;
        bad[80] = 1;
        writeBytes(dir / "p.tpack", bad);
        CHECK(PackageReader::open(dir / "p.tpack").error().code == ErrorCode::Unsupported);
    }
}

TEST_CASE("package: patch, removal markers and diff") {
    TempDir dir;
    PackageBuilder base;
    REQUIRE(base.addBytes("keep.bin", pattern(2048, 1)));
    REQUIRE(base.addBytes("change.bin", pattern(4096, 2)));
    REQUIRE(base.addBytes("drop.bin", pattern(100, 3)));
    REQUIRE(base.build({.output = dir / "base.tpack", .name = "game", .chunkBytes = 1024}));

    PackageBuilder next;
    REQUIRE(next.addBytes("keep.bin", pattern(2048, 1)));
    auto changed = pattern(4096, 2);
    changed[3000] ^= 1; // 네 청크 중 하나만 바뀐다
    REQUIRE(next.addBytes("change.bin", changed));
    REQUIRE(next.addBytes("new.bin", pattern(500, 4)));
    REQUIRE(next.addRemoval("drop.bin", AssetId::fromPath("assets://drop.bin")));
    PackageBuildOptions o{.output = dir / "patch.tpack", .name = "game-patch", .version = "1.0.1",
                          .kind = PackageKind::Patch, .chunkBytes = 1024};
    o.dependencies.push_back({PackageId::fromName("game"), "game", "1.0.0"});
    REQUIRE(next.build(o));

    auto a = PackageReader::open(dir / "base.tpack");
    auto p = PackageReader::open(dir / "patch.tpack");
    REQUIRE(a);
    REQUIRE(p);
    CHECK((*p)->info().kind == PackageKind::Patch);
    REQUIRE((*p)->info().dependencies.size() == 1);
    CHECK((*p)->info().dependencies[0].version == "1.0.0");
    CHECK((*p)->find("drop.bin")->removed);
    CHECK((*p)->read("drop.bin").error().code == ErrorCode::NotFound);

    const auto d = diffPackages(**a, **p);
    CHECK(d.added == std::vector<std::string>{"new.bin"});
    CHECK(d.removed == std::vector<std::string>{"drop.bin"});
    CHECK(d.changed == std::vector<std::string>{"change.bin"});
    CHECK(d.unchanged == std::vector<std::string>{"keep.bin"});
    CHECK(d.newChunkBytes == 1024 + 500);

    // VFS: 패치를 위에 마운트하면 삭제 표시가 하위 마운트의 파일을 가리고, 목록에서도 빠진다
    VirtualFileSystem vfs;
    auto baseProvider = std::make_shared<PackageFileProvider>(*a);
    auto patchProvider = std::make_shared<PackageFileProvider>(*p);
    REQUIRE(vfs.mount("assets://", baseProvider));
    auto patchMount = vfs.mount("assets://", patchProvider, {.priority = 10});
    REQUIRE(patchMount);
    CHECK(*vfs.readAll("assets://change.bin") == changed);
    CHECK(*vfs.readAll("assets://keep.bin") == pattern(2048, 1));
    CHECK(patchProvider->hides("drop.bin"));
    CHECK(!vfs.exists("assets://drop.bin"));
    CHECK(vfs.open("assets://drop.bin").error().code == ErrorCode::NotFound);
    CHECK(vfs.stat("assets://drop.bin").error().code == ErrorCode::NotFound);
    auto listing = vfs.list("assets://");
    REQUIRE(listing);
    for (const auto& item : *listing) {
        CHECK(item.path.toString() != "assets://drop.bin");
    }
    // 패치 마운트 해제 시 하위 베이스 파일이 다시 보인다
    const u64 revBefore = vfs.mountRevision();
    REQUIRE(vfs.unmount(*patchMount));
    CHECK(vfs.mountRevision() > revBefore);
    CHECK(vfs.exists("assets://drop.bin"));
    CHECK(*vfs.readAll("assets://drop.bin") == pattern(100, 3));
}

TEST_CASE("package: file provider streams through VFS") {
    TempDir dir;
    PackageBuilder b;
    const auto data = pattern(9000, 11);
    REQUIRE(b.addBytes("tex/a.bin", data));
    REQUIRE(b.addBytes("tex/sub/b.bin", std::vector<u8>{1}));
    REQUIRE(b.build({.output = dir / "p.tpack", .chunkBytes = 2048}));
    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("pak://", std::make_shared<PackageFileProvider>(*pack), {.readOnly = true}));
    auto st = vfs.stat("pak://tex");
    REQUIRE(st);
    CHECK(st->directory);
    auto ls = vfs.list("pak://tex");
    REQUIRE(ls);
    REQUIRE(ls->size() == 2);
    auto f = vfs.open("pak://tex/a.bin");
    REQUIRE(f);
    std::vector<u8> mid(3000);
    REQUIRE(readExact(**f, 3000, mid));
    CHECK(std::equal(mid.begin(), mid.end(), data.begin() + 3000));
    CHECK(*vfs.readAll("pak://tex/a.bin") == data);
    CHECK(!vfs.write("pak://tex/new.bin", std::vector<u8>{1}));
}

TEST_CASE("package: v0.2 parallel build determinism, progress, cancellation, and readParallel") {
    TempDir dir;
    PackageBuilder b;
    for (int i = 0; i < 16; ++i) {
        REQUIRE(b.addBytes("assets/file_" + std::to_string(i) + ".bin", pattern(static_cast<usize>(10000 + i * 333), static_cast<u8>(i % 5))));
    }
    axiontela::JobSystem jobs4(4);
    axiontela::JobSystem jobs8(8);

    const auto p0 = dir / "det0.tpack";
    const auto p4 = dir / "det4.tpack";
    const auto p8 = dir / "det8.tpack";
    u64 progressCalls = 0;
    u64 lastDone = 0;
    REQUIRE(b.build({.output = p0, .name = "det", .version = "1.0.0", .chunkBytes = 2048}));
    REQUIRE(b.build({.output = p4,
                     .name = "det",
                     .version = "1.0.0",
                     .chunkBytes = 2048,
                     .jobs = &jobs4,
                     .onProgress = [&](u64 done, u64 total, u64, u64) {
                         ++progressCalls;
                         CHECK(done >= lastDone);
                         CHECK(done <= total);
                         lastDone = done;
                     }}));
    REQUIRE(b.build({.output = p8, .name = "det", .version = "1.0.0", .chunkBytes = 2048, .jobs = &jobs8}));
    CHECK(progressCalls == 16);
    CHECK(lastDone == 16);

    // 0 · 4 · 8 워커 빌드 결과는 바이트 단위로 완전히 동일해야 한다
    auto bytes0 = axiontela::io::readFile(p0);
    auto bytes4 = axiontela::io::readFile(p4);
    auto bytes8 = axiontela::io::readFile(p8);
    REQUIRE(bytes0);
    REQUIRE(bytes4);
    REQUIRE(bytes8);
    CHECK(*bytes0 == *bytes4);
    CHECK(*bytes0 == *bytes8);

    // 빌드 취소 시 기존 패키지 파일이 손상되지 않는다
    axiontela::CancellationSource cancel;
    cancel.requestCancel();
    auto cancelled = b.build({.output = p0, .name = "det", .version = "2.0.0", .chunkBytes = 2048, .jobs = &jobs4, .cancelToken = cancel.token()});
    REQUIRE(!cancelled);
    CHECK(cancelled.error().code == ErrorCode::Cancelled);
    CHECK(*axiontela::io::readFile(p0) == *bytes0);

    // readParallel: 멀티 청크 에셋 병렬 읽기 결과 일치
    auto reader = PackageReader::open(p4);
    REQUIRE(reader);
    const PackageEntry* entry = (*reader)->find("assets/file_15.bin");
    REQUIRE(entry != nullptr);
    auto seq = (*reader)->read(*entry);
    auto par = (*reader)->readParallel(*entry, &jobs4);
    REQUIRE(seq);
    REQUIRE(par);
    CHECK(*seq == *par);
}

TEST_CASE("package: v0.1.0 compatibility fixture (.tpack & .tmeta)") {
    const std::filesystem::path fixtureDir = std::filesystem::path(THESORYTA_SOURCE_DIR) / "tests/fixtures/v0.1.0";
    const auto packPath = fixtureDir / "compat_v0_1_0.tpack";
    REQUIRE(std::filesystem::exists(packPath));
    auto reader = PackageReader::open(packPath);
    REQUIRE(reader);
    CHECK((*reader)->info().name == "compat-v0.1.0");
    CHECK((*reader)->info().version == "1.0.0");
    CHECK((*reader)->info().formatMajor == 1);
    CHECK((*reader)->info().formatMinor == 0);
    CHECK((*reader)->verify().ok());

    auto hello = (*reader)->read("hello.txt");
    REQUIRE(hello);
    CHECK(std::string(reinterpret_cast<const char*>(hello->data()), hello->size()) == "Hello from Thesoryta v0.1.0\n");

    auto data = (*reader)->read("data.bin");
    REQUIRE(data);
    REQUIRE(data->size() == 256);
    for (usize i = 0; i < 256; ++i) {
        CHECK((*data)[i] == static_cast<u8>(i));
    }

    // v0.1.0 .tmeta 사이드카 파싱 호환성
    auto sidecarText = axiontela::io::readFile(fixtureDir / "hello.txt.tmeta");
    REQUIRE(sidecarText);
    auto meta = parseSidecar(*sidecarText);
    REQUIRE(meta);
    CHECK(meta->id.valid());
}
