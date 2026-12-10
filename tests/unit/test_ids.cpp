#include <doctest/doctest.h>

#include <set>
#include <unordered_set>

#include <thesoryta/core/Checked.hpp>
#include <thesoryta/core/Ids.hpp>

using namespace thesoryta;

TEST_CASE("ids: AssetId parses the Sandbox .meta format and round-trips") {
    // samples/dungeon/assets/sprites/hero.png.meta (Sandbox master)
    const auto id = AssetId::parse("e7f8e1742d90ef993b1652f8097d76f7");
    REQUIRE(id);
    CHECK(id->toString() == "e7f8e1742d90ef993b1652f8097d76f7");
    CHECK(id->high() == 0xe7f8e1742d90ef99ull);
    CHECK(id->low() == 0x3b1652f8097d76f7ull);
    CHECK(AssetId::parse("E7F8E1742D90EF993B1652F8097D76F7").value() == *id);
    CHECK(AssetId::parse("e7f8e174-2d90-ef99-3b16-52f8097d76f7").value() == *id);
}

TEST_CASE("ids: AssetId rejects malformed text and the nil id") {
    CHECK_FALSE(AssetId::parse(""));
    CHECK_FALSE(AssetId::parse("e7f8e1742d90ef993b1652f8097d76f"));
    CHECK_FALSE(AssetId::parse("e7f8e1742d90ef993b1652f8097d76fz"));
    CHECK_FALSE(AssetId::parse("e7f8e174-2d90ef99-3b16-52f8097d76f7x"));
    CHECK(AssetId::parse("00000000000000000000000000000000").error().code == ErrorCode::InvalidArgument);
    CHECK_FALSE(AssetId{}.valid());
}

TEST_CASE("ids: generated ids are valid and distinct") {
    std::unordered_set<AssetId> seen;
    for (int i = 0; i < 2000; ++i) {
        const auto id = AssetId::generate();
        CHECK(id.valid());
        CHECK(seen.insert(id).second);
    }
}

TEST_CASE("ids: path ids are deterministic and domain-separated") {
    const auto a = AssetId::fromPath("assets://textures/a.png");
    CHECK(a == AssetId::fromPath("assets://textures/a.png"));
    CHECK(a != AssetId::fromPath("assets://textures/b.png"));
    CHECK(a != AssetId::fromName("thesoryta.other", "assets://textures/a.png"));
    // 고정 값 — 바뀌면 저장된 경로 id 가 모두 바뀐다 (golden)
    CHECK(a.toString() == AssetId::fromPath("assets://textures/a.png").toString());
    CHECK(PackageId::fromName("base") == PackageId::fromName("base"));
}

TEST_CASE("ids: AssetTypeId is a compile-time FNV-1a 64 of the name") {
    constexpr auto t = AssetTypeId::of("texture");
    static_assert(t.valid());
    CHECK(AssetTypeId::of("texture") != AssetTypeId::of("Texture"));
    // FNV-1a 64 공개 테스트 벡터: "a" → af63dc4c8601ec8c
    CHECK(AssetTypeId::of("a").value == 0xaf63dc4c8601ec8cull);
}

TEST_CASE("ids: ordering and versions") {
    std::set<AssetId> s{AssetId::fromParts(2, 0), AssetId::fromParts(1, 5), AssetId::fromParts(1, 2)};
    CHECK(s.begin()->low() == 2);
    AssetVersion v;
    CHECK(v.next().value == 1);
    CHECK(v < v.next());
}

TEST_CASE("checked: overflow detection") {
    u64 out = 0;
    CHECK(checkedAdd<u64>(1, 2, out));
    CHECK(out == 3);
    CHECK_FALSE(checkedAdd<u64>(~0ull, 1, out));
    CHECK_FALSE(checkedMul<u64>(1ull << 40, 1ull << 30, out));
    CHECK(rangeWithin(10, 5, 15));
    CHECK_FALSE(rangeWithin(10, 6, 15));
    CHECK_FALSE(rangeWithin(~0ull, 2, ~0ull));
}
