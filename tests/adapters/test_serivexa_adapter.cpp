#include <doctest/doctest.h>

#include <thesoryta/serivexa/MetadataJson.hpp>

using namespace thesoryta;
using namespace thesoryta::serivexa_adapter;

TEST_CASE("serivexa adapter: JSON metadata export/import roundtrip and deterministic hash") {
    AssetMetadata m;
    m.id = AssetId::fromPath("assets://textures/hero.png");
    m.name = "hero.png";
    m.typeName = "texture";
    m.sourcePath = "art/hero.png";
    m.virtualPath = "assets://textures/hero.png";
    m.contentHash = ContentHash::of(std::string_view("pixel-data"));
    m.fileSize = 4096;
    m.version = AssetVersion{3};
    m.tags = {"hd", "character"};
    m.dependencies.push_back({AssetId::fromPath("assets://shaders/pbr.hlsl"), DependencyKind::Required, {}});
    m.properties["image.width"] = i64{512};
    m.properties["image.srgb"] = true;
    m.properties["image.format"] = std::string("rgba8");
    m.normalize();

    auto json = exportMetadataJson(m, {.pretty = true, .sortKeys = true});
    REQUIRE(json);
    auto back = importMetadataJson(*json);
    REQUIRE(back);
    CHECK(*back == m);

    // 태그 순서가 달라도 normalize 후 결정론적 해시는 동일해야 한다
    AssetMetadata m2 = m;
    m2.tags = {"character", "hd"};
    auto h1 = deterministicMetadataHash(m);
    auto h2 = deterministicMetadataHash(m2);
    REQUIRE(h1);
    REQUIRE(h2);
    CHECK(*h1 == *h2);
}

TEST_CASE("serivexa adapter: Sandbox legacy .meta schema migration and validation") {
    const auto id = AssetId::fromPath("assets://models/crate.glb");
    const auto depId = AssetId::fromPath("assets://textures/crate.png");
    const std::string legacyJson = std::string(R"({
        "schemaVersion": 1,
        "guid": ")") + id.toString() + R"(",
        "asset_type": "model",
        "source": "raw/crate.glb",
        "virtual_path": "assets://models/crate.glb",
        "dependencies": [")" + depId.toString() + R"("],
        "tags": ["prop"]
    })";

    auto migrated = importMetadataJson(legacyJson);
    REQUIRE(migrated);
    CHECK(migrated->id == id);
    CHECK(migrated->typeName == "model");
    CHECK(migrated->sourcePath == "raw/crate.glb");
    CHECK(migrated->virtualPath == "assets://models/crate.glb");
    REQUIRE(migrated->dependencies.size() == 1);
    CHECK(migrated->dependencies[0].id == depId);
    CHECK(migrated->dependencies[0].kind == DependencyKind::Required);

    // 지원하지 않는 상위 스키마 버전은 Unsupported
    CHECK(importMetadataJson(R"({"schemaVersion": 99, "id": ")" + id.toString() + R"("})").error().code ==
          ErrorCode::Unsupported);
}
