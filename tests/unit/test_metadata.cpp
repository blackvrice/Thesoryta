#include <doctest/doctest.h>

#include <algorithm>

#include <thesoryta/registry/FormatDetection.hpp>
#include <thesoryta/registry/Metadata.hpp>

using namespace thesoryta;

namespace {
AssetMetadata sample() {
    AssetMetadata m;
    m.id = AssetId::parse("e7f8e1742d90ef993b1652f8097d76f7").value();
    m.name = "player";
    m.typeName = "texture";
    m.sourcePath = "textures/player.png";
    m.virtualPath = "assets://textures/player.png";
    m.contentHash = ContentHash::of(std::string_view("png"));
    m.fileSize = 3;
    m.createdNs = -5;
    m.modifiedNs = 1'700'000'000'000'000'000;
    m.version = AssetVersion{7};
    m.importer = "image";
    m.importerVersion = 2;
    m.importSettings = "{\"srgb\":true}";
    m.dependencies.push_back({AssetId::fromParts(1, 2), DependencyKind::Required, ContentHash::of(std::string_view("d"))});
    m.dependencies.push_back({AssetId::fromParts(3, 4), DependencyKind::Soft, {}});
    m.tags = {"hero", "character", "hero"};
    m.author = "Team";
    m.license = "MIT";
    m.properties["flag"] = true;
    m.properties["blob"] = std::vector<u8>{1, 2, 3};
    m.properties["note"] = std::string("line1\nline2 = x\\y");
    ImageMetadata{.width = 512, .height = 256, .channels = 4, .pixelFormat = "rgba8", .colorSpace = "srgb"}.writeTo(m.properties);
    m.normalize();
    return m;
}
} // namespace

TEST_CASE("metadata: normalize sorts and dedups tags") {
    const auto m = sample();
    CHECK(m.tags == std::vector<std::string>{"character", "hero"});
}

TEST_CASE("metadata: binary encoding round-trips and is deterministic") {
    const auto m = sample();
    std::vector<u8> a;
    std::vector<u8> b;
    encodeMetadata(m, a);
    encodeMetadata(m, b);
    CHECK(a == b);
    auto back = decodeMetadata(a);
    REQUIRE(back);
    CHECK(*back == m);
}

TEST_CASE("metadata: decoder rejects truncation, trailing bytes and bad counts") {
    std::vector<u8> bytes;
    encodeMetadata(sample(), bytes);
    for (usize cut = 0; cut < bytes.size(); cut += 7) {
        CHECK_FALSE(decodeMetadata(std::span<const u8>(bytes.data(), cut)));
    }
    std::vector<u8> extra(bytes.size() + 1); // 끝에 0 한 바이트 (복사 뒤 push_back 은 GCC 14 -Warray-bounds 오탐)
    std::copy(bytes.begin(), bytes.end(), extra.begin());
    CHECK_FALSE(decodeMetadata(extra));
    auto badVersion = bytes;
    badVersion[0] = 99;
    CHECK(decodeMetadata(badVersion).error().code == ErrorCode::VersionMismatch);
}

TEST_CASE("metadata: validation catches nil ids, self dependency and bad tags") {
    auto m = sample();
    m.dependencies.push_back({m.id, DependencyKind::Required, {}});
    CHECK_FALSE(validateMetadata(m));
    m = sample();
    m.tags.push_back("Bad Tag");
    CHECK_FALSE(validateMetadata(m));
    m = sample();
    m.id = {};
    CHECK_FALSE(validateMetadata(m));
    m = sample();
    m.typeName.clear();
    CHECK_FALSE(validateMetadata(m));
}

TEST_CASE("metadata: sidecar text round-trips (except byte properties)") {
    auto m = sample();
    const std::string text = writeSidecar(m);
    CHECK(text.starts_with("# thesoryta asset metadata v1\n"));
    auto back = parseSidecar(text);
    REQUIRE(back);
    CHECK(back->id == m.id);
    CHECK(back->typeName == "texture");
    CHECK(back->tags == m.tags);
    CHECK(back->dependencies == m.dependencies);
    CHECK(back->properties.at("note") == m.properties.at("note"));
    CHECK_FALSE(back->properties.contains("blob"));
    CHECK(ImageMetadata::readFrom(back->properties).width == 512);
    CHECK(writeSidecar(*back) == writeSidecar([&] { auto c = m; c.properties.erase("blob"); return c; }()));
}

TEST_CASE("metadata: sidecar parser rejects malformed input") {
    CHECK_FALSE(parseSidecar("id = e7f8e1742d90ef993b1652f8097d76f7\ntype = x\n")); // 머리 없음
    CHECK_FALSE(parseSidecar("# thesoryta asset metadata v1\ntype = x\n"));          // id 없음
    CHECK_FALSE(parseSidecar("# thesoryta asset metadata v1\nid = zz\ntype = x\n"));
    CHECK_FALSE(parseSidecar("# thesoryta asset metadata v1\nid = e7f8e1742d90ef993b1652f8097d76f7\ntype = x\nwhat = 1\n"));
    CHECK_FALSE(parseSidecar("# thesoryta asset metadata v1\nid = e7f8e1742d90ef993b1652f8097d76f7\ntype = x\nproperty.a:i = 1.5\n"));
    CHECK_FALSE(parseSidecar("# thesoryta asset metadata v1\nid = e7f8e1742d90ef993b1652f8097d76f7\ntype = x\nname = a\\q\n"));
    CHECK(parseSidecar("# thesoryta asset metadata v1\r\nid = e7f8e1742d90ef993b1652f8097d76f7\r\ntype = x\r\n"));
}

TEST_CASE("metadata: typed views read and write their namespace only") {
    PropertyMap p;
    AudioMetadata{.sampleRate = 48000, .channels = 2, .durationSeconds = 1.5, .codec = "vorbis"}.writeTo(p);
    ModelMetadata model;
    model.vertexCount = 1u << 20;
    model.boundsMax[1] = 2.5;
    model.writeTo(p);
    CHECK(AudioMetadata::readFrom(p).sampleRate == 48000);
    CHECK(AudioMetadata::readFrom(p).durationSeconds == doctest::Approx(1.5));
    CHECK(ModelMetadata::readFrom(p).vertexCount == (1u << 20));
    CHECK(ModelMetadata::readFrom(p).boundsMax[1] == doctest::Approx(2.5));
    CHECK(ImageMetadata::readFrom(p).width == 0);
    CHECK_FALSE(p.contains("audio.bitrate")); // 기본값은 쓰지 않는다
}

TEST_CASE("format detection: content wins over a wrong extension") {
    const u8 png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0};
    auto d = detectFormat("txt", png);
    CHECK(d.typeName == "image");
    CHECK(d.format == "png");
    CHECK(d.byContent);
    const u8 wav[] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
    CHECK(detectFormat("", wav).typeName == "audio");
    const u8 glb[] = {'g', 'l', 'T', 'F', 2, 0, 0, 0};
    CHECK(detectFormat("glb", glb).format == "glb");
    CHECK(detectFormat("gltf", {}).typeName == "model");
    CHECK(detectFormat("safetensors", {}).typeName == "ai.model");
    CHECK(detectFormat("weird", {}).typeName == "binary");
    CHECK(isPrecompressedFormat("png"));
    CHECK_FALSE(isPrecompressedFormat("bmp"));
}
