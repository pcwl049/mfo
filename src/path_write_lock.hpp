#pragma once
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

namespace host {
// Named mutexes avoid placing lock files in a read-only installation. The key
// is stable across processes; a collision would only serialize unrelated writes.
class PathWriteLock {
public:
    explicit PathWriteLock(const std::filesystem::path& path) {
        auto key = std::filesystem::weakly_canonical(std::filesystem::absolute(path)).native();
        int size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, key.data(),
                                 static_cast<int>(key.size()), nullptr, 0, nullptr, nullptr, 0);
        if (!size) fail("Normalize lock path", GetLastError());
        std::wstring lower(size, L'\0');
        if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, key.data(),
                           static_cast<int>(key.size()), lower.data(), size, nullptr, nullptr, 0))
            fail("Normalize lock path", GetLastError());
        std::uint64_t hash = 14695981039346656037ull;
        for (auto unit : lower) hash = (hash ^ unit) * 1099511628211ull;
        auto name = L"Global\\VRChatOscHost.Write." + std::to_wstring(hash);
        handle_ = CreateMutexW(nullptr, FALSE, name.c_str());
        if (!handle_) fail("Open module write lock", GetLastError());
        auto result = WaitForSingleObject(handle_, 5000);
        if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) return;
        auto error = result == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
        CloseHandle(handle_);
        fail("Wait for another module writer", error);
    }
    ~PathWriteLock() {
        ReleaseMutex(handle_);
        CloseHandle(handle_);
    }
    PathWriteLock(const PathWriteLock&) = delete;
    PathWriteLock& operator=(const PathWriteLock&) = delete;
private:
    [[noreturn]] static void fail(const char* what, DWORD code) {
        throw std::system_error(static_cast<int>(code), std::system_category(), what);
    }
    HANDLE handle_{};
};
}
