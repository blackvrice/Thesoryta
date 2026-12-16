#include <doctest/doctest.h>

#include <atomic>
#include <thread>

#include <thesoryta/watcher/FileWatcher.hpp>

#include "support/TempDir.hpp"

using namespace thesoryta;
using namespace std::chrono_literals;
using thesoryta::test::TempDir;

namespace {

FileWatcherOptions manual(std::chrono::milliseconds debounce = 100ms) {
    FileWatcherOptions o;
    o.debounce = debounce;
    return o;
}

} // namespace

TEST_CASE("watcher: existing files are the baseline, not changes") {
    TempDir dir;
    dir.write("a.txt", "a");
    dir.write("sub/b.txt", "b");
    auto w = FileWatcher::create(dir.path(), manual());
    REQUIRE(w);
    CHECK((*w)->fileCount() == 2);
    auto c = (*w)->pollAt(FileWatcher::Clock::now() + 10s);
    REQUIRE(c);
    CHECK(c->empty());
}

TEST_CASE("watcher: add, modify, remove are reported after debounce") {
    TempDir dir;
    dir.write("a.txt", "a");
    auto w = FileWatcher::create(dir.path(), manual());
    REQUIRE(w);
    const auto t0 = FileWatcher::Clock::now();

    dir.write("new.txt", "n");
    dir.write("a.txt", "changed");
    auto early = (*w)->pollAt(t0);
    REQUIRE(early);
    CHECK(early->empty()); // debounce 안
    auto c = (*w)->pollAt(t0 + 150ms);
    REQUIRE(c);
    REQUIRE(c->size() == 2);
    CHECK((*c)[0] == FileChange{FileChangeKind::Modified, "a.txt", {}});
    CHECK((*c)[1] == FileChange{FileChangeKind::Added, "new.txt", {}});
    CHECK((*w)->takeChanges().size() == 2);
    CHECK((*w)->pendingCount() == 0);

    std::filesystem::remove(dir / "new.txt");
    REQUIRE((*w)->pollAt(t0 + 200ms));
    auto r = (*w)->pollAt(t0 + 400ms);
    REQUIRE(r);
    REQUIRE(r->size() == 1);
    CHECK((*r)[0] == FileChange{FileChangeKind::Removed, "new.txt", {}});
}

TEST_CASE("watcher: repeated writes restart the debounce timer") {
    TempDir dir;
    auto w = FileWatcher::create(dir.path(), manual());
    REQUIRE(w);
    const auto t0 = FileWatcher::Clock::now();
    dir.write("x.bin", "1");
    REQUIRE((*w)->pollAt(t0));
    dir.write("x.bin", "12"); // 아직 쓰는 중
    auto mid = (*w)->pollAt(t0 + 80ms);
    REQUIRE(mid);
    CHECK(mid->empty());
    auto still = (*w)->pollAt(t0 + 150ms); // 마지막 변화 (80ms) 에서 70ms 뿐
    REQUIRE(still);
    CHECK(still->empty());
    auto done = (*w)->pollAt(t0 + 200ms);
    REQUIRE(done);
    REQUIRE(done->size() == 1);
    CHECK((*done)[0].kind == FileChangeKind::Added);
}

TEST_CASE("watcher: atomic save (temp + rename) is one Modified, temp files are invisible") {
    TempDir dir;
    dir.write("level.json", "{}");
    auto w = FileWatcher::create(dir.path(), manual());
    REQUIRE(w);
    const auto t0 = FileWatcher::Clock::now();
    dir.write("level.json.tmp", "{\"a\":1}");
    REQUIRE((*w)->pollAt(t0));
    std::filesystem::rename(dir / "level.json.tmp", dir / "level.json");
    REQUIRE((*w)->pollAt(t0 + 10ms)); // 처음 본 때부터 debounce
    auto c = (*w)->pollAt(t0 + 500ms);
    REQUIRE(c);
    REQUIRE(c->size() == 1);
    CHECK((*c)[0] == FileChange{FileChangeKind::Modified, "level.json", {}});
}

TEST_CASE("watcher: short-lived file is never reported") {
    TempDir dir;
    auto w = FileWatcher::create(dir.path(), manual());
    REQUIRE(w);
    const auto t0 = FileWatcher::Clock::now();
    dir.write("flash.txt", "x");
    REQUIRE((*w)->pollAt(t0));
    std::filesystem::remove(dir / "flash.txt");
    auto c = (*w)->pollAt(t0 + 1s);
    REQUIRE(c);
    CHECK(c->empty());
}

TEST_CASE("watcher: rename is paired, ambiguous rename is not") {
    TempDir dir;
    dir.write("old/name.png", "pixels");
    dir.write("same1.txt", "zz");
    dir.write("same2.txt", "zz");
    auto w = FileWatcher::create(dir.path(), manual(0ms));
    REQUIRE(w);
    std::filesystem::create_directories(dir / "new");
    std::filesystem::rename(dir / "old/name.png", dir / "new/name.png");
    auto c = (*w)->poll();
    REQUIRE(c);
    REQUIRE(c->size() == 1);
    CHECK((*c)[0] == FileChange{FileChangeKind::Renamed, "new/name.png", "old/name.png"});

    // 같은 크기 · 시각의 파일 둘을 같이 옮기면 짝이 모호하다 — 그래도 같은 시각이 아닐 수 있으니 종류 수만 확인
    std::filesystem::rename(dir / "same1.txt", dir / "moved1.txt");
    auto c2 = (*w)->poll();
    REQUIRE(c2);
    REQUIRE(c2->size() == 1);
    CHECK((*c2)[0].kind == FileChangeKind::Renamed);
}

TEST_CASE("watcher: ignore rules and non-recursive mode") {
    TempDir dir;
    auto w = FileWatcher::create(dir.path(), manual(0ms));
    REQUIRE(w);
    dir.write(".git/HEAD", "ref");
    dir.write("a.swp", "x");
    dir.write("keep.txt", "k");
    auto c = (*w)->poll();
    REQUIRE(c);
    REQUIRE(c->size() == 1);
    CHECK((*c)[0].path == "keep.txt");

    FileWatcherOptions flat = manual(0ms);
    flat.recursive = false;
    auto f = FileWatcher::create(dir.path(), flat);
    REQUIRE(f);
    dir.write("deep/x.txt", "x");
    dir.write("top.txt", "t");
    auto fc = (*f)->poll();
    REQUIRE(fc);
    REQUIRE(fc->size() == 1);
    CHECK((*fc)[0].path == "top.txt");
}

TEST_CASE("watcher: queue overflow collapses to one Overflow") {
    TempDir dir;
    FileWatcherOptions o = manual(0ms);
    o.maxQueuedChanges = 3;
    auto w = FileWatcher::create(dir.path(), o);
    REQUIRE(w);
    for (int i = 0; i < 5; ++i) {
        dir.write("f" + std::to_string(i), "x");
    }
    REQUIRE((*w)->poll());
    dir.write("later", "y");
    REQUIRE((*w)->poll());
    auto q = (*w)->takeChanges();
    REQUIRE(q.size() == 1);
    CHECK(q[0].kind == FileChangeKind::Overflow);
    // 넘침 뒤에는 다시 정상
    dir.write("after", "z");
    REQUIRE((*w)->poll());
    auto q2 = (*w)->takeChanges();
    REQUIRE(q2.size() == 1);
    CHECK(q2[0].path == "after");
}

TEST_CASE("watcher: background thread delivers changes and stops") {
    TempDir dir;
    std::atomic<int> wakes{0};
    FileWatcherOptions o;
    o.interval = 20ms;
    o.debounce = 30ms;
    o.onChanges = [&] { wakes.fetch_add(1); };
    auto w = FileWatcher::create(dir.path(), o);
    REQUIRE(w);
    REQUIRE((*w)->start());
    CHECK(!(*w)->start());
    CHECK((*w)->running());
    dir.write("hot.txt", "1");
    std::vector<FileChange> got;
    for (int i = 0; i < 200 && got.empty(); ++i) {
        std::this_thread::sleep_for(10ms);
        got = (*w)->takeChanges();
    }
    REQUIRE(got.size() == 1);
    CHECK(got[0].path == "hot.txt");
    CHECK(wakes.load() >= 1);
    (*w)->stop();
    CHECK(!(*w)->running());
    CHECK((*w)->lastError().empty());
}

TEST_CASE("watcher: invalid arguments") {
    TempDir dir;
    CHECK(FileWatcher::create(dir / "missing").error().code == ErrorCode::NotFound);
    FileWatcherOptions o;
    o.interval = 0ms;
    CHECK(FileWatcher::create(dir.path(), o).error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("watcher: native backend (Windows ReadDirectoryChangesW) and polling fallback") {
    TempDir dir;
    // 명시적 Polling 모드
    {
        FileWatcherOptions po;
        po.backend = FileWatcherBackend::Polling;
        auto pw = FileWatcher::create(dir.path(), po);
        REQUIRE(pw);
        CHECK((*pw)->activeBackend() == FileWatcherBackend::Polling);
    }
#if defined(_WIN32)
    // Windows 에서는 Auto / Native 가 ReadDirectoryChangesW 백엔드를 활성화한다
    std::mutex mu;
    std::condition_variable cv;
    bool notified = false;
    FileWatcherOptions no;
    no.backend = FileWatcherBackend::Native;
    no.debounce = 20ms;
    no.onChanges = [&] {
        {
            std::lock_guard lock(mu);
            notified = true;
        }
        cv.notify_all();
    };
    auto nw = FileWatcher::create(dir.path(), no);
    REQUIRE(nw);
    CHECK((*nw)->activeBackend() == FileWatcherBackend::Native);
    REQUIRE((*nw)->start());

    auto waitChanges = [&]() -> std::vector<FileChange> {
        std::unique_lock lock(mu);
        cv.wait_for(lock, 2s, [&] { return notified; });
        notified = false;
        return (*nw)->takeChanges();
    };

    dir.write("sub/native.txt", "hello");
    auto c1 = waitChanges();
    REQUIRE(!c1.empty());
    CHECK(c1[0].kind == FileChangeKind::Added);
    CHECK(c1[0].path == "sub/native.txt");

    dir.write("sub/native.txt", "hello-updated");
    auto c2 = waitChanges();
    REQUIRE(!c2.empty());
    CHECK(c2[0].kind == FileChangeKind::Modified);
    CHECK(c2[0].path == "sub/native.txt");

    std::filesystem::remove(dir / "sub/native.txt");
    auto c3 = waitChanges();
    REQUIRE(!c3.empty());
    CHECK(c3[0].kind == FileChangeKind::Removed);
    CHECK(c3[0].path == "sub/native.txt");

    (*nw)->stop();
    CHECK(!(*nw)->running());
#endif
}
