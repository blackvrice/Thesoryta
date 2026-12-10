#include <thesoryta/watcher/FileWatcher.hpp>

#include <algorithm>

#include <axiontela/io/FileIo.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace fs = std::filesystem;

std::string_view fileChangeKindName(FileChangeKind k) noexcept {
    switch (k) {
    case FileChangeKind::Added:
        return "added";
    case FileChangeKind::Modified:
        return "modified";
    case FileChangeKind::Removed:
        return "removed";
    case FileChangeKind::Renamed:
        return "renamed";
    case FileChangeKind::Overflow:
        return "overflow";
    }
    return "unknown";
}

FileWatcher::FileWatcher(fs::path root, FileWatcherOptions options) : m_root(std::move(root)), m_options(std::move(options)) {}

FileWatcher::~FileWatcher() {
    stop();
}

Result<std::unique_ptr<FileWatcher>> FileWatcher::create(const fs::path& root, FileWatcherOptions options) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        return makeError(ErrorCode::NotFound, "watch root is not a directory", axiontela::io::displayPath(root));
    }
    if (options.interval.count() <= 0 || options.debounce.count() < 0 || options.maxQueuedChanges == 0) {
        return makeError(ErrorCode::InvalidArgument, "watcher interval must be > 0, debounce >= 0, maxQueuedChanges > 0");
    }
    auto w = std::make_unique<FileWatcher>(root, std::move(options));
    auto initial = w->scan();
    if (!initial) {
        return std::unexpected(initial.error());
    }
    w->m_reported = std::move(*initial);
    return w;
}

Result<FileWatcher::Snapshot> FileWatcher::scan() const {
    Snapshot snap;
    std::error_code ec;
    if (!fs::is_directory(m_root, ec)) {
        return makeError(ErrorCode::NotFound, "watch root disappeared", axiontela::io::displayPath(m_root));
    }
    auto ignored = [&](std::string_view name, bool isFile) {
        if (std::find(m_options.ignoreNames.begin(), m_options.ignoreNames.end(), name) != m_options.ignoreNames.end()) {
            return true;
        }
        if (isFile) {
            for (const auto& s : m_options.ignoreSuffixes) {
                if (!s.empty() && name.ends_with(s)) {
                    return true;
                }
            }
        }
        return false;
    };
    fs::recursive_directory_iterator it(m_root, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        return makeError(ErrorCode::IoError, "cannot list watch root: " + ec.message(), axiontela::io::displayPath(m_root));
    }
    for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            // 훑는 중에 폴더가 사라지는 것은 정상 — 다음 훑기에서 맞춘다
            ec.clear();
            continue;
        }
        const fs::directory_entry& entry = *it;
        const std::u8string name8 = entry.path().filename().u8string();
        const std::string_view name(reinterpret_cast<const char*>(name8.data()), name8.size());
        std::error_code e2;
        if (entry.is_symlink(e2)) {
            it.disable_recursion_pending();
            continue;
        }
        const bool dir = entry.is_directory(e2);
        if (dir) {
            if (ignored(name, false) || !m_options.recursive) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!entry.is_regular_file(e2) || ignored(name, true)) {
            continue;
        }
        const u64 size = entry.file_size(e2);
        if (e2) {
            continue; // 사라졌다
        }
        const auto t = entry.last_write_time(e2);
        if (e2) {
            continue;
        }
        const std::u8string rel8 = entry.path().lexically_relative(m_root).generic_u8string();
        snap.emplace(std::string(reinterpret_cast<const char*>(rel8.data()), rel8.size()),
                     FileState{size, static_cast<i64>(t.time_since_epoch().count())});
        if (snap.size() > m_options.maxFiles) {
            return makeError(ErrorCode::OutOfRange, "watch root has more than maxFiles files", axiontela::io::displayPath(m_root));
        }
    }
    return snap;
}

Result<std::vector<FileChange>> FileWatcher::poll() {
    return pollAt(Clock::now());
}

Result<std::vector<FileChange>> FileWatcher::pollAt(Clock::time_point now) {
    std::lock_guard lock(m_pollMutex);
    auto current = scan();
    if (!current) {
        return std::unexpected(current.error());
    }
    // 1. 보고한 상태와 다른 경로를 pending 에 올린다 (상태가 또 바뀌면 시계를 다시 잰다)
    auto touch = [&](const std::string& path, bool exists, FileState st) {
        auto [it, inserted] = m_pending.try_emplace(path);
        Pending& p = it->second;
        if (inserted || p.exists != exists || p.state != st) {
            p.exists = exists;
            p.state = st;
            p.lastChange = now;
        }
    };
    for (const auto& [path, st] : *current) {
        const auto r = m_reported.find(path);
        if (r == m_reported.end() || r->second != st) {
            touch(path, true, st);
        } else {
            m_pending.erase(path); // 원래대로 돌아왔다 (생겼다 사라짐 · 같은 내용으로 되돌림)
        }
    }
    for (const auto& [path, st] : m_reported) {
        if (!current->contains(path)) {
            touch(path, false, {});
        }
    }
    for (auto it = m_pending.begin(); it != m_pending.end();) {
        const bool reportedHas = m_reported.contains(it->first);
        if (!reportedHas && !current->contains(it->first)) {
            it = m_pending.erase(it); // 보고하기 전에 생겼다 사라졌다
        } else {
            ++it;
        }
    }

    // 2. debounce 가 지난 것을 확정한다
    std::vector<std::pair<std::string, FileState>> added;
    std::vector<std::pair<std::string, FileState>> removed;
    std::vector<FileChange> changes;
    for (auto it = m_pending.begin(); it != m_pending.end();) {
        if (now - it->second.lastChange < m_options.debounce) {
            ++it;
            continue;
        }
        const auto r = m_reported.find(it->first);
        if (it->second.exists) {
            if (r == m_reported.end()) {
                added.emplace_back(it->first, it->second.state);
                m_reported.emplace(it->first, it->second.state);
            } else {
                r->second = it->second.state;
                changes.push_back({FileChangeKind::Modified, it->first, {}});
            }
        } else if (r != m_reported.end()) {
            removed.emplace_back(it->first, r->second);
            m_reported.erase(r);
        }
        it = m_pending.erase(it);
    }

    // 3. 이름 바꾸기 짝짓기 (크기 · 수정 시각이 같고 양쪽 모두 짝이 하나뿐일 때)
    std::vector<bool> addUsed(added.size(), false);
    for (const auto& [oldPath, oldState] : removed) {
        usize match = added.size();
        usize matches = 0;
        for (usize i = 0; i < added.size(); ++i) {
            if (!addUsed[i] && added[i].second == oldState) {
                match = i;
                ++matches;
            }
        }
        usize reverse = 0;
        if (matches == 1) {
            for (const auto& [p2, s2] : removed) {
                reverse += s2 == oldState ? 1 : 0;
            }
        }
        if (matches == 1 && reverse == 1) {
            addUsed[match] = true;
            changes.push_back({FileChangeKind::Renamed, added[match].first, oldPath});
        } else {
            changes.push_back({FileChangeKind::Removed, oldPath, {}});
        }
    }
    for (usize i = 0; i < added.size(); ++i) {
        if (!addUsed[i]) {
            changes.push_back({FileChangeKind::Added, added[i].first, {}});
        }
    }
    std::sort(changes.begin(), changes.end(), [](const FileChange& a, const FileChange& b) {
        return a.path != b.path ? a.path < b.path : a.kind < b.kind;
    });
    enqueue(changes);
    return changes;
}

void FileWatcher::enqueue(std::vector<FileChange> changes) {
    if (changes.empty()) {
        return;
    }
    std::lock_guard lock(m_queueMutex);
    const bool alreadyOverflowed = !m_queue.empty() && m_queue.front().kind == FileChangeKind::Overflow;
    if (alreadyOverflowed) {
        return; // 받는 쪽이 어차피 전체를 다시 훑는다
    }
    if (m_queue.size() + changes.size() > m_options.maxQueuedChanges) {
        m_queue.clear();
        m_queue.push_back({FileChangeKind::Overflow, {}, {}});
        return;
    }
    m_queue.insert(m_queue.end(), std::make_move_iterator(changes.begin()), std::make_move_iterator(changes.end()));
}

std::vector<FileChange> FileWatcher::takeChanges() {
    std::lock_guard lock(m_queueMutex);
    return std::exchange(m_queue, {});
}

usize FileWatcher::pendingCount() const {
    std::lock_guard lock(m_queueMutex);
    return m_queue.size();
}

std::string FileWatcher::lastError() const {
    std::lock_guard lock(m_queueMutex);
    return m_lastError;
}

usize FileWatcher::fileCount() const {
    std::lock_guard lock(m_pollMutex);
    return m_reported.size();
}

Result<void> FileWatcher::start() {
    std::lock_guard lock(m_threadMutex);
    if (m_thread.joinable()) {
        return makeError(ErrorCode::AlreadyExists, "watcher is already running");
    }
    m_stopRequested = false;
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread([this] { loop(); });
    return {};
}

void FileWatcher::stop() {
    std::thread t;
    {
        std::lock_guard lock(m_threadMutex);
        m_stopRequested = true;
        t = std::move(m_thread);
    }
    m_cv.notify_all();
    if (t.joinable()) {
        t.join();
    }
    m_running.store(false, std::memory_order_release);
}

void FileWatcher::loop() {
    for (;;) {
        {
            std::unique_lock lock(m_threadMutex);
            if (m_cv.wait_for(lock, m_options.interval, [this] { return m_stopRequested; })) {
                return;
            }
        }
        auto r = poll();
        bool notify = false;
        {
            std::lock_guard lock(m_queueMutex);
            if (!r) {
                m_lastError = r.error().message;
            } else {
                m_lastError.clear();
                notify = !r->empty();
            }
        }
        if (notify && m_options.onChanges) {
            m_options.onChanges();
        }
    }
}

} // namespace thesoryta
