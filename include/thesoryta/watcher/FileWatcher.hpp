#pragma once
// 폴더 변경 감시 (Watcher) — Hot Reload 의 입력.
//
//   auto w = thesoryta::FileWatcher::create("./project/assets", {.debounce = 150ms});
//   (*w)->start();                         // 백그라운드 스레드가 interval 마다 훑는다
//   for (auto& c : (*w)->takeChanges())    // 소유자 스레드 (게임 루프) 에서 꺼낸다
//       if (c.kind == FileChangeKind::Modified) reload(c.path);
//
// 구현: 폴링 (주기적으로 크기 · 수정 시각을 비교). 운영체제 알림 (ReadDirectoryChangesW · inotify · FSEvents) 은
// 쓰지 않는다 — 모든 플랫폼 · 네트워크 드라이브 · 컨테이너에서 같은 동작을 보장하는 대신 지연 = interval + debounce,
// 비용 = 감시 파일 수에 비례 (docs/BENCHMARKS.md). 운영체제 알림 백엔드는 [계획] (docs/ROADMAP.md).
//
// 동작 규칙:
//   - debounce: 파일 상태 (크기 · 수정 시각 · 존재) 가 debounce 동안 바뀌지 않아야 보고한다 — 쓰는 중인 파일 · 여러 번의
//     저장을 한 번으로 모은다. 그 사이 생겼다 사라진 임시 파일은 보고하지 않는다 (원자적 저장: tmp 에 쓰고 이름 바꾸기 → Modified 하나).
//   - 이름 바꾸기: 같은 훑기에서 사라진 파일과 생긴 파일의 크기 · 수정 시각이 같고 짝이 하나뿐이면 Renamed. 아니면 Removed + Added.
//     (내용 해시가 아니라 추정이다 — 확실한 것이 필요하면 Removed/Added 로 다룬다)
//   - 넘침: 쌓인 변경이 maxQueuedChanges 를 넘으면 큐를 비우고 Overflow 하나를 넣는다 → 받는 쪽은 전체를 다시 훑는다.
//   - 링크는 따라가지 않는다. ignoreNames 의 폴더 · 파일, ignoreSuffixes 로 끝나는 파일은 보지 않는다.
//   - 수정 시각의 해상도가 낮은 파일 시스템 (FAT 2 초) 에서 같은 크기로 빠르게 고친 것은 놓칠 수 있다.
//
// 스레드 안전: takeChanges · pendingCount · stop 은 아무 스레드에서 불러도 된다. poll 은 start 중이 아닐 때만 (수동 모드).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <thesoryta/core/Types.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

enum class FileChangeKind : u8 { Added, Modified, Removed, Renamed, Overflow };
[[nodiscard]] std::string_view fileChangeKindName(FileChangeKind k) noexcept;

enum class FileWatcherBackend : u8 { Auto = 0, Native = 1, Polling = 2 };
[[nodiscard]] std::string_view fileWatcherBackendName(FileWatcherBackend b) noexcept;

struct FileChange {
    FileChangeKind kind = FileChangeKind::Modified;
    std::string path;    // 루트 기준 상대 경로 ('/', UTF-8). Overflow 면 빈 문자열
    std::string oldPath; // Renamed 의 옛 경로
    friend bool operator==(const FileChange&, const FileChange&) = default;
};

struct FileWatcherOptions {
    std::chrono::milliseconds interval{250};
    std::chrono::milliseconds debounce{150};
    bool recursive = true;
    FileWatcherBackend backend = FileWatcherBackend::Auto;
    std::vector<std::string> ignoreNames = {".git", ".svn", ".thesoryta", ".DS_Store", "Thumbs.db"};
    std::vector<std::string> ignoreSuffixes = {".tmp", "~", ".swp", ".part", ".crdownload"};
    usize maxQueuedChanges = 65536;
    usize maxFiles = 1'000'000; // 넘으면 훑기 오류 (거대한 폴더를 실수로 감시하는 것 방지)
    // 백그라운드 훑기가 변경을 큐에 넣은 뒤 부른다 (감시 스레드에서 — 짧게: 깨우기 신호만)
    std::function<void()> onChanges{};
};

class FileWatcher {
public:
    using Clock = std::chrono::steady_clock;

    [[nodiscard]] static Result<std::unique_ptr<FileWatcher>> create(const std::filesystem::path& root,
                                                                     FileWatcherOptions options = {});
    ~FileWatcher();
    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return m_root; }

    // 수동 모드: 지금 훑고 (now 기준 debounce) 확정된 변경을 큐에 넣고 그 변경을 돌려준다
    Result<std::vector<FileChange>> poll();
    Result<std::vector<FileChange>> pollAt(Clock::time_point now);

    // 백그라운드 모드
    Result<void> start();
    void stop();
    [[nodiscard]] bool running() const noexcept { return m_running.load(std::memory_order_acquire); }

    // 쌓인 변경을 꺼낸다 (차례대로)
    [[nodiscard]] std::vector<FileChange> takeChanges();
    [[nodiscard]] usize pendingCount() const;
    // 마지막 백그라운드 훑기 오류 (없으면 빈 문자열)
    [[nodiscard]] std::string lastError() const;
    // 감시 중인 파일 수 (마지막으로 확정한 상태)
    [[nodiscard]] usize fileCount() const;
    // 실제 활성화된 백엔드 (Native 또는 Polling)
    [[nodiscard]] FileWatcherBackend activeBackend() const noexcept { return m_activeBackend; }

    FileWatcher(std::filesystem::path root, FileWatcherOptions options);

private:
    struct FileState {
        u64 size = 0;
        i64 mtime = 0;
        friend bool operator==(const FileState&, const FileState&) = default;
    };
    struct Pending {
        bool exists = false;
        FileState state;
        Clock::time_point lastChange;
    };
    using Snapshot = std::map<std::string, FileState, std::less<>>;

    Result<Snapshot> scan() const;
    bool isIgnoredPath(std::string_view relPath, bool isFile) const;
    std::vector<FileChange> flushDebouncedLocked(Clock::time_point now);
    void enqueue(std::vector<FileChange> changes);
    void loop();
    void loopNative();

    std::filesystem::path m_root;
    FileWatcherOptions m_options;
    FileWatcherBackend m_activeBackend = FileWatcherBackend::Polling;
    struct NativeHolder;
    std::unique_ptr<NativeHolder> m_native;
    Snapshot m_reported; // 마지막으로 보고한 상태
    std::map<std::string, Pending, std::less<>> m_pending;
    mutable std::mutex m_pollMutex; // poll 은 한 번에 하나

    mutable std::mutex m_queueMutex;
    std::vector<FileChange> m_queue;
    std::string m_lastError;

    std::atomic<bool> m_running{false};
    std::mutex m_threadMutex;
    std::condition_variable m_cv;
    bool m_stopRequested = false;
    std::thread m_thread;
};

} // namespace thesoryta
