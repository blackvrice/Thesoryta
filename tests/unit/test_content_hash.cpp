#include <doctest/doctest.h>

#include <thesoryta/core/ContentHash.hpp>

using namespace thesoryta;

TEST_CASE("content hash: SHA-256 test vectors") {
    CHECK(ContentHash::of(std::string_view("")).toString() ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(ContentHash::of(std::string_view("abc")).toString() ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("content hash: parse round-trips and rejects garbage") {
    const auto h = ContentHash::of(std::string_view("abc"));
    CHECK(ContentHash::parse(h.toString()).value() == h);
    CHECK_FALSE(ContentHash::parse("abc"));
    CHECK_FALSE(ContentHash::parse(std::string(64, 'g')));
    CHECK(ContentHash{}.isZero());
    CHECK_FALSE(h.isZero());
}

TEST_CASE("content hash: streaming equals one-shot and fields do not alias") {
    ContentHasher a;
    a.update(std::string_view("ab"));
    a.update(std::string_view("c"));
    CHECK(a.finish() == ContentHash::of(std::string_view("abc")));

    ContentHasher x;
    x.updateField("ab");
    x.updateField("c");
    ContentHasher y;
    y.updateField("a");
    y.updateField("bc");
    CHECK(x.finish() != y.finish());
}
