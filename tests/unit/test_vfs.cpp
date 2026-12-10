#include <doctest/doctest.h>

#include <thread>

#include <thesoryta/vfs/MemoryFileProvider.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using thesoryta::test::bytesOf;
using thesoryta::test::textOf;

namespace {
std::shared_ptr<MemoryFileProvider> memWith(std::initializer_list<std::pair<std::string_view, std::string_view>> files) {
    auto m = std::make_shared<MemoryFileProvider>();
    for (const auto& [p, c] : files) {
        REQUIRE(m->add(p, c));
    }
    return m;
}
} // namespace

TEST_CASE("vfs: mount, read, stat and partial read") {
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("assets://", memWith({{"a/hello.txt", "hello world"}})));
    CHECK(vfs.readText("assets://a/hello.txt").value() == "hello world");
    CHECK(vfs.stat("assets://a/hello.txt").value().size == 11);
    CHECK(vfs.stat("assets://a").value().directory);
    CHECK(textOf(vfs.readRange("assets://a/hello.txt", 6, 5).value()) == "world");
    CHECK(vfs.readRange("assets://a/hello.txt", 6, 6).error().code == ErrorCode::OutOfRange);
    CHECK(vfs.readAll("assets://missing").error().code == ErrorCode::NotFound);
    CHECK(vfs.readAll("other://a/hello.txt").error().code == ErrorCode::NotFound);
    CHECK_FALSE(vfs.exists("assets://a/../../x"));
}

TEST_CASE("vfs: priority overlay, specificity and mount order") {
    VirtualFileSystem vfs;
    const auto base = vfs.mount("assets://", memWith({{"x.txt", "base"}, {"only-base.txt", "b"}}));
    REQUIRE(base);
    const auto mod = vfs.mount("assets://", memWith({{"x.txt", "mod"}}), {.priority = 10, .name = "mod"});
    REQUIRE(mod);
    CHECK(vfs.readText("assets://x.txt").value() == "mod");
    CHECK(vfs.readText("assets://only-base.txt").value() == "b"); // 위가 없으면 아래로
    CHECK(vfs.resolve("assets://x.txt").value().mount == *mod);

    // 같은 우선순위면 더 구체적인 마운트 지점이 먼저
    REQUIRE(vfs.mount("assets://deep", memWith({{"x.txt", "deep"}})));
    REQUIRE(vfs.mount("assets://", memWith({{"deep/x.txt", "shallow-later"}})));
    CHECK(vfs.readText("assets://deep/x.txt").value() == "deep");

    REQUIRE(vfs.unmount(*mod));
    CHECK(vfs.readText("assets://x.txt").value() == "base");
    CHECK(vfs.unmount(*mod).error().code == ErrorCode::NotFound);
}

TEST_CASE("vfs: equal priority — the most recent mount wins") {
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("assets://", memWith({{"x", "first"}})));
    REQUIRE(vfs.mount("assets://", memWith({{"x", "second"}})));
    CHECK(vfs.readText("assets://x").value() == "second");
}

TEST_CASE("vfs: listing merges mounts and shows nested mount points") {
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("assets://", memWith({{"a.txt", "1"}, {"dir/b.txt", "2"}})));
    REQUIRE(vfs.mount("assets://", memWith({{"a.txt", "override"}, {"c.txt", "3"}}), {.priority = 1}));
    REQUIRE(vfs.mount("assets://textures", memWith({{"t.png", "png"}})));
    auto top = vfs.list("assets://");
    REQUIRE(top);
    std::vector<std::string> names;
    for (const auto& e : *top) {
        names.push_back(e.path.toString());
    }
    CHECK(names == std::vector<std::string>{"assets://a.txt", "assets://c.txt", "assets://dir", "assets://textures"});
    CHECK((*top)[0].size == 8); // 우선순위가 높은 쪽 크기
    auto all = vfs.list("assets://", true);
    REQUIRE(all);
    CHECK(all->size() == 6);
}

TEST_CASE("vfs: writes go to the first writable mount; read-only mounts are skipped") {
    VirtualFileSystem vfs;
    auto ro = std::make_shared<MemoryFileProvider>(false);
    auto rw = std::make_shared<MemoryFileProvider>(true);
    REQUIRE(vfs.mount("save://", ro, {.priority = 5}));
    REQUIRE(vfs.mount("save://", rw));
    REQUIRE(vfs.writeText("save://slot1.dat", "progress"));
    CHECK(rw->fileCount() == 1);
    CHECK(ro->fileCount() == 0);
    auto onlyRo = std::make_shared<MemoryFileProvider>(true);
    VirtualFileSystem vfs2;
    REQUIRE(vfs2.mount("x://", onlyRo, {.readOnly = true}));
    CHECK(vfs2.writeText("x://a", "b").error().code == ErrorCode::PermissionDenied);
    REQUIRE(vfs.remove("save://slot1.dat"));
    CHECK_FALSE(vfs.exists("save://slot1.dat"));
}

TEST_CASE("vfs: aliases") {
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("assets://", memWith({{"textures/hero.png", "png"}})));
    REQUIRE(vfs.addAlias("tex", "assets://textures"));
    CHECK(vfs.readText("tex://hero.png").value() == "png");
    CHECK(vfs.canonical("tex://hero.png").value().toString() == "assets://textures/hero.png");
    CHECK_FALSE(vfs.readText("tex://../secret"));
    CHECK_FALSE(vfs.addAlias("assets", "tex://x")); // 마운트가 있는 scheme
    CHECK_FALSE(vfs.mount("tex://", memWith({})));   // 별칭 scheme 에 마운트
    REQUIRE(vfs.addAlias("loop1", "loop2://"));
    REQUIRE(vfs.addAlias("loop2", "loop1://"));
    CHECK_FALSE(vfs.canonical("loop1://x"));
}

TEST_CASE("vfs: memory provider snapshots open files and keeps files and dirs apart") {
    auto m = std::make_shared<MemoryFileProvider>();
    REQUIRE(m->add("a/b", "x"));
    CHECK(m->add("a", "file-over-dir").error().code == ErrorCode::AlreadyExists);
    CHECK(m->add("a/b/c", "dir-over-file").error().code == ErrorCode::AlreadyExists);
    auto f = m->open("a/b");
    REQUIRE(f);
    REQUIRE(m->add("a/b", "changed"));
    CHECK((*f)->size() == 1);
    CHECK((*f)->view().size() == 1);
}

TEST_CASE("vfs: concurrent reads while mounting and unmounting") {
    VirtualFileSystem vfs;
    REQUIRE(vfs.mount("assets://", memWith({{"x", "stable"}})));
    std::atomic<bool> stop{false};
    std::atomic<int> failures{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back([&] {
            while (!stop.load()) {
                auto r = vfs.readText("assets://x");
                if (!r || (*r != "stable" && *r != "overlay")) {
                    failures.fetch_add(1);
                }
            }
        });
    }
    for (int i = 0; i < 200; ++i) {
        auto id = vfs.mount("assets://", memWith({{"x", "overlay"}}), {.priority = 1});
        REQUIRE(id);
        REQUIRE(vfs.unmount(*id));
    }
    stop = true;
    for (auto& t : readers) {
        t.join();
    }
    CHECK(failures.load() == 0);
}
