#include <doctest/doctest.h>

#include <thread>

#include <axiontela/task/JobSystem.hpp>

#include <thesoryta/manager/AssetManager.hpp>
#include <thesoryta/vfs/LocalFileProvider.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>
#include <thesoryta/watcher/FileWatcher.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using namespace std::chrono_literals;
using thesoryta::test::TempDir;

TEST_CASE("hot reload: watcher change reloads the loaded asset") {
    TempDir dir;
    dir.write("ui/title.txt", "Old Title");
    dir.write("other.txt", "x");
    auto vfs = std::make_shared<VirtualFileSystem>();
    REQUIRE(vfs->mount("assets://", *LocalFileProvider::create(dir.path())));
    auto watcher = FileWatcher::create(dir.path(), {.debounce = 0ms});
    REQUIRE(watcher);
    auto m = AssetManager::create({.vfs = vfs});
    REQUIRE(m);
    (*m)->setHotReloadSource(watcher->get(), "assets://");
    std::vector<AssetEvent> events;
    (*m)->subscribe([&](const AssetEvent& e) { events.push_back(e); });

    auto title = (*m)->loadNow<TextAsset>("assets://ui/title.txt");
    REQUIRE(title);
    // 원자적 저장 흉내: tmp 에 쓰고 이름 바꾸기
    dir.write("ui/title.txt.tmp", "New Title!");
    std::filesystem::rename(dir / "ui/title.txt.tmp", dir / "ui/title.txt");
    dir.write("other.txt", "changed but not loaded");
    REQUIRE((*watcher)->poll());
    REQUIRE((*m)->waitIdle());
    CHECK(title->get()->text == "New Title!");
    CHECK(title->version() == 2);
    REQUIRE(events.size() == 2);
    CHECK(events[1].kind == AssetEventKind::Reloaded);
    CHECK(events[1].path == "assets://ui/title.txt");
}

TEST_CASE("hot reload: deleting a file keeps the loaded object; bad edit keeps the old object") {
    TempDir dir;
    dir.write("a.txt", "A");
    auto vfs = std::make_shared<VirtualFileSystem>();
    REQUIRE(vfs->mount("assets://", *LocalFileProvider::create(dir.path())));
    auto watcher = FileWatcher::create(dir.path(), {.debounce = 0ms});
    REQUIRE(watcher);
    auto m = AssetManager::create({.vfs = vfs});
    REQUIRE(m);
    (*m)->setHotReloadSource(watcher->get(), "assets://");
    auto a = (*m)->loadNow<TextAsset>("assets://a.txt");
    REQUIRE(a);
    dir.write("a.txt", "\xff\xff\xff");
    REQUIRE((*watcher)->poll());
    REQUIRE((*m)->waitIdle());
    CHECK(a->get()->text == "A");
    CHECK(a->error().has_value());
    std::filesystem::remove(dir / "a.txt");
    REQUIRE((*watcher)->poll());
    REQUIRE((*m)->waitIdle());
    CHECK(a->ready());
    CHECK(a->get()->text == "A");
}

TEST_CASE("hot reload: background watcher thread with async loads") {
    TempDir dir;
    dir.write("cfg.json", "{\"v\":1}");
    auto vfs = std::make_shared<VirtualFileSystem>();
    REQUIRE(vfs->mount("assets://", *LocalFileProvider::create(dir.path())));
    FileWatcherOptions wo;
    wo.interval = 10ms;
    wo.debounce = 20ms;
    auto watcher = FileWatcher::create(dir.path(), wo);
    REQUIRE(watcher);
    axiontela::JobSystem jobs(2);
    auto m = AssetManager::create({.vfs = vfs, .jobs = &jobs});
    REQUIRE(m);
    (*m)->setHotReloadSource(watcher->get(), "assets://");
    auto cfg = (*m)->loadNow<TextAsset>("assets://cfg.json");
    REQUIRE(cfg);
    REQUIRE((*watcher)->start());
    dir.write("cfg.json", "{\"v\":2,\"extra\":true}");
    for (int i = 0; i < 300 && cfg->version() < 2; ++i) {
        (*m)->update();
        std::this_thread::sleep_for(5ms);
    }
    (*watcher)->stop();
    REQUIRE((*m)->waitIdle());
    CHECK(cfg->version() == 2);
    CHECK(cfg->get()->text == "{\"v\":2,\"extra\":true}");
}
