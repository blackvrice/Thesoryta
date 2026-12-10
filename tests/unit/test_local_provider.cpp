#include <doctest/doctest.h>

#include <array>
#include <cstdlib>

#include <thesoryta/vfs/LocalFileProvider.hpp>
#include <thesoryta/vfs/RandomAccessFile.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::bytesOf;
using thesoryta::test::TempDir;

TEST_CASE("local provider: reads files under the root") {
    TempDir dir;
    dir.write("assets/textures/player.png", "PNGDATA");
    dir.write("assets/텍스트/안녕.txt", "hi");
    auto p = LocalFileProvider::create(dir / "assets");
    REQUIRE(p);
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("assets://", *p));
    CHECK(vfs.readText("assets://textures/player.png").value() == "PNGDATA");
    CHECK(vfs.readText("assets://텍스트/안녕.txt").value() == "hi");
    CHECK(vfs.stat("assets://textures").value().directory);
    CHECK(vfs.stat("assets://textures/player.png").value().modifiedNs > 0);
    auto listing = vfs.list("assets://", true);
    REQUIRE(listing);
    CHECK(listing->size() == 4);
    CHECK((*p)->osPath("textures/player.png").has_value());
}

TEST_CASE("local provider: enforces exact case on every platform") {
    TempDir dir;
    dir.write("assets/Player.png", "x");
    auto p = LocalFileProvider::create(dir / "assets");
    REQUIRE(p);
    CHECK((*p)->open("Player.png"));
    auto wrong = (*p)->open("player.png");
    REQUIRE_FALSE(wrong);
    CHECK(wrong.error().code == ErrorCode::NotFound);

    LocalFileProviderOptions lax;
    lax.enforceCase = false;
    auto q = LocalFileProvider::create(dir / "assets", lax);
    REQUIRE(q);
#if defined(_WIN32) || defined(__APPLE__)
    CHECK((*q)->open("player.png")); // 대소문자를 구분하지 않는 기본 파일 시스템
#endif
}

TEST_CASE("local provider: links that leave the root are refused") {
    TempDir dir;
    dir.write("secret/key.txt", "SECRET");
    dir.write("assets/ok.txt", "ok");
    std::error_code ec;
    std::filesystem::create_directory_symlink(dir / "secret", dir / "assets/escape", ec);
    if (ec) {
        // Windows 에서 개발자 모드가 아니면 심볼릭 링크를 만들 권한이 없다 — 정션으로 시험한다
#if defined(_WIN32)
        const std::string cmd = "mklink /J \"" + (dir / "assets/escape").string() + "\" \"" + (dir / "secret").string() + "\" >nul";
        if (std::system(cmd.c_str()) != 0) {
            MESSAGE("cannot create a link or junction here — skipped");
            return;
        }
#else
        MESSAGE("cannot create a symlink here — skipped");
        return;
#endif
    }
    auto p = LocalFileProvider::create(dir / "assets");
    REQUIRE(p);
    auto r = (*p)->open("escape/key.txt");
    REQUIRE_FALSE(r);
    CHECK(r.error().code == ErrorCode::PermissionDenied);
    CHECK((*p)->stat("escape").error().code == ErrorCode::PermissionDenied);
    CHECK((*p)->open("ok.txt"));
    LocalFileProviderOptions rw;
    rw.readOnly = false;
    auto w = LocalFileProvider::create(dir / "assets", rw);
    REQUIRE(w);
    CHECK((*w)->write("escape/new.txt", bytesOf("x")).error().code == ErrorCode::PermissionDenied);
    CHECK_FALSE(std::filesystem::exists(dir / "secret/new.txt"));
}

TEST_CASE("local provider: atomic write, remove, read-only refusal") {
    TempDir dir;
    LocalFileProviderOptions o;
    o.readOnly = false;
    o.createRoot = true;
    auto p = LocalFileProvider::create(dir / "out", o);
    REQUIRE(p);
    REQUIRE((*p)->write("a/b/c.bin", bytesOf("123")));
    CHECK(std::filesystem::file_size(dir / "out/a/b/c.bin") == 3);
    REQUIRE((*p)->remove("a/b/c.bin"));
    CHECK((*p)->remove("a/b/c.bin").error().code == ErrorCode::NotFound);
    auto ro = LocalFileProvider::create(dir / "out");
    REQUIRE(ro);
    CHECK((*ro)->write("x", bytesOf("1")).error().code == ErrorCode::PermissionDenied);
    CHECK(LocalFileProvider::create(dir / "missing").error().code == ErrorCode::NotFound);
}

TEST_CASE("random access file: positional reads and bounds") {
    TempDir dir;
    dir.write("f.bin", "0123456789");
    auto f = RandomAccessFile::open(dir / "f.bin");
    REQUIRE(f);
    CHECK(f->size() == 10);
    std::array<u8, 4> buf{};
    CHECK(f->readAt(3, buf).value() == 4);
    CHECK(buf[0] == '3');
    CHECK(f->readAt(8, buf).value() == 2);
    CHECK(f->readAt(11, buf).error().code == ErrorCode::OutOfRange);
    CHECK(RandomAccessFile::open(dir / "nope").error().code == ErrorCode::NotFound);
    CHECK_FALSE(RandomAccessFile::open(dir.path()));
}
