#include <doctest/doctest.h>

#include <thesoryta/vfs/VirtualPath.hpp>

using namespace thesoryta;

TEST_CASE("virtual path: normalizes separators, dots and duplicate slashes") {
    auto p = VirtualPath::parse("assets://textures\\..\\audio//./bgm.ogg");
    REQUIRE(p);
    CHECK(p->scheme() == "assets");
    CHECK(p->path() == "audio/bgm.ogg");
    CHECK(p->toString() == "assets://audio/bgm.ogg");
    CHECK(p->filename() == "bgm.ogg");
    CHECK(p->extension() == "ogg");
    CHECK(p->parent().toString() == "assets://audio");
    CHECK(VirtualPath::parse("assets://").value().isRoot());
    CHECK(VirtualPath::parse("assets:///a").value().path() == "a");
}

TEST_CASE("virtual path: rejects escapes and non-portable names") {
    CHECK(VirtualPath::parse("assets://../secret").error().code == ErrorCode::PermissionDenied);
    CHECK(VirtualPath::parse("assets://a/../../b").error().code == ErrorCode::PermissionDenied);
    CHECK_FALSE(VirtualPath::parse("assets://c:/windows"));
    CHECK_FALSE(VirtualPath::parse("assets://a/file.txt:stream"));
    CHECK_FALSE(VirtualPath::parse("assets://con"));
    CHECK_FALSE(VirtualPath::parse("assets://dir/LPT1.txt"));
    CHECK_FALSE(VirtualPath::parse("assets://trailing./x"));
    CHECK_FALSE(VirtualPath::parse("assets://space /x"));
    CHECK_FALSE(VirtualPath::parse(std::string("assets://a\0b", 12)));
    CHECK_FALSE(VirtualPath::parse("assets://a?b"));
    CHECK_FALSE(VirtualPath::parse("Assets://x"));
    CHECK_FALSE(VirtualPath::parse("no-scheme/x"));
    CHECK(VirtualPath::parse("assets://console.txt")); // "con" 이 접두사일 뿐
}

TEST_CASE("virtual path: UTF-8 is validated strictly") {
    CHECK(VirtualPath::parse("assets://텍스처/플레이어.png"));
    CHECK_FALSE(VirtualPath::parse("assets://\xC0\xAF"));         // overlong '/'
    CHECK_FALSE(VirtualPath::parse("assets://\xED\xA0\x80"));     // surrogate
    CHECK_FALSE(VirtualPath::parse("assets://\xF4\x90\x80\x80")); // > U+10FFFF
    CHECK_FALSE(VirtualPath::parse("assets://\xE2\x82"));         // truncated
}

TEST_CASE("virtual path: limits on length and depth") {
    SecurityLimits limits;
    limits.maxPathDepth = 3;
    CHECK(VirtualPath::parse("a://x/y/z", limits));
    CHECK(VirtualPath::parse("a://w/x/y/z", limits).error().code == ErrorCode::OutOfRange);
    limits.maxPathBytes = 8;
    CHECK(VirtualPath::make("a", "123456789", limits).error().code == ErrorCode::OutOfRange);
}

TEST_CASE("virtual path: startsWith is segment-aware and join normalizes") {
    const auto a = VirtualPath::parse("assets://tex/hero.png").value();
    CHECK(a.startsWith(VirtualPath::parse("assets://tex").value()));
    CHECK(a.startsWith(VirtualPath::parse("assets://").value()));
    CHECK_FALSE(a.startsWith(VirtualPath::parse("assets://te").value()));
    CHECK_FALSE(a.startsWith(VirtualPath::parse("other://tex").value()));
    CHECK(VirtualPath::parse("assets://tex").value().join("../audio/x.ogg").value().toString() == "assets://audio/x.ogg");
    CHECK_FALSE(VirtualPath::parse("assets://tex").value().join("../../x"));
}
