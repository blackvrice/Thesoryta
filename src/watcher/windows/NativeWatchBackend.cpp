#include "../NativeWatchBackend.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <vector>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

namespace detail {

namespace {

std::string wideToUtf8Slash(const wchar_t* wstr, int wlen) {
    if (wlen <= 0) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<usize>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, out.data(), needed, nullptr, nullptr);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

class Win32WatchBackend final : public INativeWatchBackend {
public:
    Win32WatchBackend(HANDLE dir, HANDLE ioEvent, HANDLE cancelEvent, bool recursive) noexcept
        : m_dir(dir), m_ioEvent(ioEvent), m_cancelEvent(cancelEvent), m_recursive(recursive), m_buffer(64 * 1024) {}

    ~Win32WatchBackend() override {
        cancel();
        if (m_pending) {
            CancelIoEx(m_dir, &m_ov);
            DWORD dummy = 0;
            GetOverlappedResult(m_dir, &m_ov, &dummy, TRUE);
            m_pending = false;
        }
        if (m_dir != INVALID_HANDLE_VALUE) {
            CloseHandle(m_dir);
        }
        if (m_ioEvent != nullptr) {
            CloseHandle(m_ioEvent);
        }
        if (m_cancelEvent != nullptr) {
            CloseHandle(m_cancelEvent);
        }
    }

    bool startRead() {
        ResetEvent(m_ioEvent);
        m_ov = OVERLAPPED{};
        m_ov.hEvent = m_ioEvent;
        constexpr DWORD kFilter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                  FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
        const BOOL ok = ReadDirectoryChangesW(m_dir, m_buffer.data(), static_cast<DWORD>(m_buffer.size()),
                                              m_recursive ? TRUE : FALSE, kFilter, nullptr, &m_ov, nullptr);
        if (!ok) {
            return false;
        }
        m_pending = true;
        return true;
    }

    bool waitEvents(std::chrono::milliseconds timeout, std::vector<NativeWatchEvent>& out) override {
        if (m_cancelled.load(std::memory_order_acquire)) {
            return false;
        }
        if (!m_pending) {
            if (!startRead()) {
                out.push_back({{}, true});
                return true;
            }
        }
        HANDLE handles[2] = {m_cancelEvent, m_ioEvent};
        const DWORD ms = timeout.count() < 0 ? 0u : static_cast<DWORD>(std::min<i64>(timeout.count(), 0x7FFFFFFF));
        const DWORD waitRes = WaitForMultipleObjects(2, handles, FALSE, ms);
        if (waitRes == WAIT_OBJECT_0 || m_cancelled.load(std::memory_order_acquire)) {
            return false;
        }
        if (waitRes == WAIT_TIMEOUT) {
            return true;
        }
        if (waitRes != WAIT_OBJECT_0 + 1) {
            out.push_back({{}, true});
            return true;
        }
        DWORD bytes = 0;
        const BOOL ok = GetOverlappedResult(m_dir, &m_ov, &bytes, FALSE);
        m_pending = false;
        if (!ok) {
            const DWORD err = GetLastError();
            if (err == ERROR_OPERATION_ABORTED) {
                return false;
            }
            out.push_back({{}, true});
            return true;
        }
        if (bytes == 0) {
            // 버퍼 오버플로: OS 가 이벤트를 요약하지 못했으므로 안전 재검색 요청
            out.push_back({{}, true});
            return true;
        }
        const u8* ptr = m_buffer.data();
        for (;;) {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(ptr);
            const int wchars = static_cast<int>(info->FileNameLength / sizeof(wchar_t));
            std::string rel = wideToUtf8Slash(info->FileName, wchars);
            if (!rel.empty()) {
                out.push_back({std::move(rel), false});
            }
            if (info->NextEntryOffset == 0) {
                break;
            }
            ptr += info->NextEntryOffset;
            if (static_cast<usize>(ptr - m_buffer.data()) >= bytes) {
                break;
            }
        }
        return true;
    }

    void cancel() override {
        m_cancelled.store(true, std::memory_order_release);
        if (m_cancelEvent != nullptr) {
            SetEvent(m_cancelEvent);
        }
    }

private:
    HANDLE m_dir = INVALID_HANDLE_VALUE;
    HANDLE m_ioEvent = nullptr;
    HANDLE m_cancelEvent = nullptr;
    bool m_recursive = true;
    std::vector<u8> m_buffer;
    OVERLAPPED m_ov{};
    bool m_pending = false;
    std::atomic<bool> m_cancelled{false};
};

} // namespace

std::unique_ptr<INativeWatchBackend> createNativeWatchBackend(const std::filesystem::path& root, bool recursive) {
    const std::wstring wroot = root.wstring();
    HANDLE dir = CreateFileW(wroot.c_str(), FILE_LIST_DIRECTORY,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (dir == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE cancelEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ioEvent == nullptr || cancelEvent == nullptr) {
        if (ioEvent != nullptr) {
            CloseHandle(ioEvent);
        }
        if (cancelEvent != nullptr) {
            CloseHandle(cancelEvent);
        }
        CloseHandle(dir);
        return nullptr;
    }
    auto backend = std::make_unique<Win32WatchBackend>(dir, ioEvent, cancelEvent, recursive);
    if (!backend->startRead()) {
        return nullptr;
    }
    return backend;
}

} // namespace detail

} // namespace thesoryta
