// 경로 공격 — 가상 경로 정규화 · 저장소 탈출 · 패키지 풀기 · 디렉터리 추가
#include <doctest/doctest.h>

#include <thesoryta/package/Package.hpp>
#include <thesoryta/vfs/LocalFileProvider.hpp>
#include <thesoryta/vfs/MemoryFileProvider.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>
#include <thesoryta/vfs/VirtualPath.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::TempDir;

TEST_CASE("security: virtual paths cannot escape or alias devices") {
    const char* bad[] = {
        "assets://../x",       "assets://a/../../x",  "assets://a/b/../../../x", "assets://C:/x",
        "assets://a:stream",   "assets://con",        "assets://NUL.txt",        "assets://lpt1.png",
        "assets://a\x01b",     "assets://trailing.",  "assets://trailing ",      "assets://wild*",
        "assets://q?",         "assets://\xC0\xAF",   "assets://\xED\xA0\x80",   "ASSETS://x",
    };
    for (const char* p : bad) {
        CHECK_MESSAGE(!VirtualPath::parse(p), p);
    }
    std::string deep = "assets://";
    for (int i = 0; i < 100; ++i) {
        deep += "d/";
    }
    deep += "f";
    CHECK(!VirtualPath::parse(deep)); // maxPathDepth
    CHECK(!VirtualPath::parse("assets://" + std::string(2000, 'a')));
}

TEST_CASE("security: VFS reads and writes stay inside the provider root") {
    TempDir dir;
    dir.write("root/inside.txt", "in");
    dir.write("outside.txt", "secret");
    auto vfs = std::make_shared<VirtualFileSystem>();
    LocalFileProviderOptions o;
    o.readOnly = false;
    REQUIRE(vfs->mount("assets://", *LocalFileProvider::create(dir / "root", o)));
    CHECK(vfs->readAll("assets://inside.txt"));
    CHECK(!vfs->readAll("assets://../outside.txt"));
    CHECK(!vfs->readAll("assets://inside.txt/../../outside.txt"));
    CHECK(!vfs->write("assets://../pwned.txt", std::vector<u8>{1}));
    CHECK(!std::filesystem::exists(dir / "pwned.txt"));
}

TEST_CASE("security: extractAll writes only inside the target") {
    TempDir dir;
    PackageBuilder b;
    REQUIRE(b.addBytes("x/y.txt", std::vector<u8>{1}));
    REQUIRE(b.build({.output = dir / "p.tpack"}));
    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    REQUIRE((*pack)->extractAll(dir / "out"));
    CHECK(std::filesystem::exists(dir / "out/x/y.txt"));
}

TEST_CASE("security: addDirectory does not follow links out of the tree") {
    TempDir dir;
    dir.write("secret/key.txt", "top secret");
    dir.write("tree/ok.txt", "fine");
    std::error_code ec;
    std::filesystem::create_directory_symlink(dir / "secret", dir / "tree/link", ec);
    if (ec) {
        MESSAGE("symlink creation not permitted here (" << ec.message() << ") — link case skipped");
    }
    std::filesystem::create_symlink(dir / "secret/key.txt", dir / "tree/filelink.txt", ec);
    PackageBuilder b;
    auto n = b.addDirectory(dir / "tree");
    REQUIRE(n);
    CHECK(*n == 1);
    REQUIRE(b.build({.output = dir / "p.tpack"}));
    auto pack = PackageReader::open(dir / "p.tpack");
    REQUIRE(pack);
    CHECK((*pack)->entries().size() == 1);
    CHECK((*pack)->find("ok.txt") != nullptr);
}

TEST_CASE("security: memory provider rejects unsafe names too") {
    MemoryFileProvider mem;
    CHECK(!mem.add("../x", std::string_view("a")));
    CHECK(!mem.add("a/../../x", std::string_view("a")));
    CHECK(!mem.add("aux", std::string_view("a")));
}
