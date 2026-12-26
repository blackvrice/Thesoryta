#include <doctest/doctest.h>

#include <algorithm>
#include <fstream>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/registry/AssetIndex.hpp>
#include <thesoryta/registry/AssetRegistry.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::TempDir;

TEST_CASE("index: save and load round-trip; corruption is detected") {
    TempDir dir;
    std::vector<AssetMetadata> metas;
    for (int i = 0; i < 50; ++i) {
        AssetMetadata m;
        m.id = AssetId::generate();
        m.typeName = "binary";
        m.virtualPath = "assets://f" + std::to_string(i);
        m.contentHash = ContentHash::of(std::to_string(i));
        m.tags = {"t" + std::to_string(i % 3)};
        metas.push_back(m);
    }
    const auto file = dir / "db/assets.tindex";
    REQUIRE(saveIndex(file, metas));
    auto back = loadIndex(file);
    REQUIRE(back);
    CHECK(*back == metas);

    // 한 바이트 바꾸기 → 체크섬 불일치
    {
        std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(100);
        f.put('\x7f');
    }
    auto bad = loadIndex(file);
    REQUIRE_FALSE(bad);
    CHECK(bad.error().code == ErrorCode::ValidationFailed);
    std::filesystem::resize_file(file, 10);
    CHECK(loadIndex(file).error().code == ErrorCode::ValidationFailed);
    CHECK(loadIndex(dir / "missing.tindex").error().code == ErrorCode::NotFound);
}

TEST_CASE("scan: sidecar ids, path ids, types and issues") {
    TempDir dir;
    dir.write("tex/hero.png", "\x89PNG\r\n\x1a\n....");
    dir.write("tex/hero.png.tmeta",
              "# thesoryta asset metadata v1\nid = e7f8e1742d90ef993b1652f8097d76f7\ntype = texture\ntag = hero\n");
    dir.write("audio/bgm.ogg", "OggS....");
    dir.write("data/broken.bin", "x");
    dir.write("data/broken.bin.tmeta", "garbage");
    dir.write("orphan.txt.tmeta", "# thesoryta asset metadata v1\nid = 11111111111111111111111111111111\ntype = text\n");
    dir.write(".git/config", "ignored");
    auto scan = scanDirectory(dir.path(), {.virtualRoot = "assets://"});
    REQUIRE(scan);
    CHECK(scan->ok());
    REQUIRE(scan->assets.size() == 3);
    CHECK(scan->assets[0].virtualPath == "assets://audio/bgm.ogg");
    CHECK(scan->assets[0].typeName == "audio");
    CHECK(scan->assets[0].id == AssetId::fromPath("assets://audio/bgm.ogg"));
    const auto& hero = scan->assets[2];
    CHECK(hero.id.toString() == "e7f8e1742d90ef993b1652f8097d76f7");
    CHECK(hero.typeName == "texture");
    CHECK(hero.tags == std::vector<std::string>{"hero"});
    CHECK(hero.contentHash == ContentHash::of(std::string_view("\x89PNG\r\n\x1a\n....")));
    CHECK(scan->unidentified == std::vector<std::string>{"audio/bgm.ogg", "data/broken.bin"});
    auto has = [&](std::string_view code, std::string_view path) {
        return std::any_of(scan->issues.begin(), scan->issues.end(),
                           [&](const ScanIssue& i) { return i.code == code && i.path == path; });
    };
    CHECK(has("S1", "data/broken.bin"));
    CHECK(has("S2", "audio/bgm.ogg"));
    CHECK(has("S4", "orphan.txt.tmeta"));
}

TEST_CASE("scan: id collisions — same content is a copy, different content is an error") {
    TempDir dir;
    const std::string side = "# thesoryta asset metadata v1\nid = 22222222222222222222222222222222\ntype = binary\n";
    dir.write("a/x.bin", "same");
    dir.write("a/x.bin.tmeta", side);
    dir.write("b/x.bin", "same");
    dir.write("b/x.bin.tmeta", side);
    auto copies = scanDirectory(dir.path());
    REQUIRE(copies);
    CHECK(copies->ok());
    CHECK(copies->assets.size() == 1);
    dir.write("b/x.bin", "different");
    auto clash = scanDirectory(dir.path());
    REQUIRE(clash);
    CHECK_FALSE(clash->ok());
    CHECK(clash->assets.empty());
    CHECK_FALSE(assignSidecarIds(dir.path(), *clash));
}

TEST_CASE("scan: assigning sidecar ids makes ids stable across renames") {
    TempDir dir;
    dir.write("models/ship.glb", "glTF....");
    auto scan = scanDirectory(dir.path());
    REQUIRE(scan);
    REQUIRE(scan->unidentified.size() == 1);
    const AssetId fixed = AssetId::fromParts(0xabc, 0xdef);
    auto n = assignSidecarIds(dir.path(), *scan, [&] { return fixed; });
    REQUIRE(n);
    CHECK(*n == 1);
    CHECK(scan->unidentified.empty());
    CHECK(scan->assets[0].id == fixed);
    std::filesystem::create_directories(dir / "renamed");
    std::filesystem::rename(dir / "models/ship.glb", dir / "renamed/boat.glb");
    std::filesystem::rename(dir / "models/ship.glb.tmeta", dir / "renamed/boat.glb.tmeta");
    auto again = scanDirectory(dir.path());
    REQUIRE(again);
    REQUIRE(again->assets.size() == 1);
    CHECK(again->assets[0].id == fixed);
    CHECK(again->assets[0].virtualPath == "assets://renamed/boat.glb");
}

TEST_CASE("scan: parallel hashing gives the same result and external sidecars are read") {
    TempDir dir;
    for (int i = 0; i < 64; ++i) {
        dir.write("f/" + std::to_string(i) + ".txt", std::string(static_cast<usize>(i * 100), 'a'));
    }
    dir.write("legacy.png", "\x89PNG\r\n\x1a\n");
    dir.write("legacy.png.meta", "{\"id\": \"e7f8e1742d90ef993b1652f8097d76f7\"}");
    axiontela::JobSystem jobs(4);
    ScanOptions o;
    o.extraSidecarSuffixes = {".meta"};
    o.externalSidecar = [](const std::filesystem::path& src) -> Result<std::optional<AssetMetadata>> {
        auto meta = src;
        meta += ".meta";
        if (!std::filesystem::exists(meta)) {
            return std::optional<AssetMetadata>{};
        }
        AssetMetadata m; // 시험용: 실제 JSON 파서는 Sandbox 어댑터가 준다
        m.id = AssetId::parse("e7f8e1742d90ef993b1652f8097d76f7").value();
        return std::optional<AssetMetadata>(m);
    };
    auto serial = scanDirectory(dir.path(), o);
    o.jobs = &jobs;
    auto parallel = scanDirectory(dir.path(), o);
    REQUIRE(serial);
    REQUIRE(parallel);
    REQUIRE(serial->assets.size() == 65);
    for (usize i = 0; i < serial->assets.size(); ++i) {
        CHECK(serial->assets[i].contentHash == parallel->assets[i].contentHash);
        CHECK(serial->assets[i].id == parallel->assets[i].id);
    }
    const auto legacy = std::find_if(serial->assets.begin(), serial->assets.end(),
                                     [](const AssetMetadata& m) { return m.virtualPath == "assets://legacy.png"; });
    REQUIRE(legacy != serial->assets.end());
    CHECK(legacy->id.toString() == "e7f8e1742d90ef993b1652f8097d76f7");
    CHECK(legacy->typeName == "image");

    AssetRegistry reg;
    REQUIRE(reg.addBatch(serial->assets));
    CHECK(reg.size() == 65);
}
