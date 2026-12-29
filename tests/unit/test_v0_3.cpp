// Thesoryta v0.3.0 단위 테스트: AssetBundleManifest 및 버전 확인
#include <doctest/doctest.h>

#include <thesoryta/core/Version.hpp>
#include <thesoryta/registry/AssetBundleManifest.hpp>

TEST_CASE("Thesoryta v0.3.0: version check") {
    CHECK(THESORYTA_VERSION_MAJOR == 0);
    CHECK(THESORYTA_VERSION_MINOR == 3);
    CHECK(THESORYTA_VERSION_PATCH == 0);
}

TEST_CASE("Thesoryta v0.3.0: AssetBundleManifest tag query and missing dependency audit") {
    thesoryta::AssetBundleManifest manifest("level_01");
    const auto texId = thesoryta::AssetId::fromPath("assets://textures/hero.png");
    const auto matId = thesoryta::AssetId::fromPath("assets://materials/hero.mat");
    const auto shaderId = thesoryta::AssetId::fromPath("assets://shaders/pbr.spv");

    CHECK(manifest.addEntry({texId, "assets://textures/hero.png", 4096, {"texture", "character"}, {}}));
    CHECK_FALSE(manifest.addEntry({texId, "dup", 10, {}, {}}));
    CHECK(manifest.addEntry({matId, "assets://materials/hero.mat", 512, {"material", "character"}, {texId, shaderId}}));

    CHECK(manifest.size() == 2);
    CHECK(manifest.totalBytes() == 4608);
    CHECK(manifest.find(texId) != nullptr);

    auto chars = manifest.queryByTag("character");
    CHECK(chars.size() == 2);
    auto mats = manifest.queryByTag("material");
    CHECK(mats.size() == 1);

    // shaderId는 번들에 없으므로 누락 의존성으로 검출되어야 한다.
    auto missing = manifest.findMissingDependencies();
    REQUIRE(missing.size() == 1);
    CHECK(missing[0] == shaderId);
}
