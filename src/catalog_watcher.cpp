#include "catalog_watcher.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>

namespace host {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

bool equal_name(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
                                static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

// No worker thread. Each watch keeps one kernel read armed; storage remains alive
// until cancellation completes, including when an atomic directory replacement occurs.
struct Read {
    Handle dir, event;
    OVERLAPPED io{};
    alignas(DWORD) std::array<std::byte, 8192> buffer;
    BY_HANDLE_FILE_INFORMATION identity{};
    bool pending = false;

    explicit Read(const fs::path& path) {
        dir.value = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (dir.value == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(dir.value, &identity)) return;
        event.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (event.value) arm();
    }
    void arm() {
        ResetEvent(event.value);
        io = {};
        io.hEvent = event.value;
        pending = ReadDirectoryChangesW(dir.value, buffer.data(), static_cast<DWORD>(buffer.size()), FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |
            FILE_NOTIFY_CHANGE_SIZE, nullptr, &io, nullptr) != FALSE;
    }
    void cancel() { if (pending) CancelIoEx(dir.value, &io); }
    bool done() const { return !pending || WaitForSingleObject(event.value, 0) == WAIT_OBJECT_0; }
    ~Read() {
        cancel();
        if (pending) WaitForSingleObject(event.value, INFINITE);
    }
    bool still_at(const fs::path& path) const {
        Handle fresh{CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS, nullptr)};
        BY_HANDLE_FILE_INFORMATION current{};
        return fresh.value != INVALID_HANDLE_VALUE && GetFileInformationByHandle(fresh.value, &current) &&
            identity.dwVolumeSerialNumber == current.dwVolumeSerialNumber &&
            identity.nFileIndexHigh == current.nFileIndexHigh && identity.nFileIndexLow == current.nFileIndexLow;
    }
};

struct Directory {
    fs::path path;
    std::wstring exact_file; // empty: immediate *.json children
    std::unique_ptr<Read> active, retiring;
    Clock::time_point inspect_at{};
    Directory(fs::path p, std::wstring file) : path(std::move(p)), exact_file(std::move(file)) {
        attach();
    }
    bool attach() {
        auto read = std::make_unique<Read>(path);
        if (!read->pending) return false;
        active = std::move(read);
        return true;
    }
    bool matches(DWORD count) const {
        if (count == 0) return true; // Windows discarded an overflowing notification batch.
        std::size_t pos = 0;
        constexpr auto header = offsetof(FILE_NOTIFY_INFORMATION, FileName);
        while (pos + header <= count) {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(active->buffer.data() + pos);
            if (info->FileNameLength > count - pos - header || info->FileNameLength % sizeof(wchar_t)) return true;
            std::wstring_view name(info->FileName, info->FileNameLength / sizeof(wchar_t));
            if (exact_file.empty() ? (name.size() >= 5 && equal_name(name.substr(name.size() - 5), L".json"))
                                   : equal_name(name, exact_file)) return true;
            if (!info->NextEntryOffset) return false;
            if (info->NextEntryOffset < header || info->NextEntryOffset > count - pos) return true;
            pos += info->NextEntryOffset;
        }
        return true;
    }
    bool poll(Clock::time_point now) {
        if (retiring) {
            if (!retiring->done()) return false;
            retiring.reset();
        }
        if (now >= inspect_at) {
            inspect_at = now + 750ms;
            if (!active) return attach(); // A previously missing directory appeared.
            if (!active->still_at(path)) {
                active->cancel();
                retiring = std::move(active);
                attach(); // Start watching the replacement before delivering its single reload.
                return true;
            }
        }
        if (!active || !active->done()) return false;
        DWORD bytes{};
        const bool ok = GetOverlappedResult(active->dir.value, &active->io, &bytes, FALSE) != FALSE;
        active->pending = false;
        const bool relevant = !ok || matches(bytes);
        if (ok) active->arm();
        if (!active->pending) active.reset();
        return relevant;
    }
};
}

struct CatalogWatcher::Impl {
    Directory modules, settings;
    std::optional<Clock::time_point> first, due;
    unsigned failures = 0;
    Impl(fs::path dir, fs::path file)
        : modules(fs::absolute(dir), {}), settings(fs::absolute(file).parent_path(), file.filename().wstring()) {}
};

CatalogWatcher::CatalogWatcher(fs::path modules, fs::path settings)
    : impl_(std::make_unique<Impl>(std::move(modules), std::move(settings))) {}
CatalogWatcher::~CatalogWatcher() = default;

bool CatalogWatcher::changed() {
    auto now = Clock::now();
    const bool modules = impl_->modules.poll(now);
    const bool settings = impl_->settings.poll(now);
    if (modules || settings) {
        if (!impl_->first) impl_->first = now;
        impl_->due = std::min(now + 140ms, *impl_->first + 1s);
        impl_->failures = 0;
    }
    if (!impl_->due || now < *impl_->due) return false;
    impl_->due.reset();
    impl_->first.reset();
    return true;
}

void CatalogWatcher::retry() {
    if (impl_->due) return;
    auto delay = 250ms * (1 << std::min(impl_->failures, 4u));
    impl_->failures = std::min(4u, impl_->failures + 1);
    impl_->due = Clock::now() + delay;
}
}
