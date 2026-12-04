#include "moekoe_process.hpp"
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <stdexcept>
#include <string>
#include <system_error>

namespace host {
namespace {
using Clock = std::chrono::steady_clock;
using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t max_packet = 65507;
constexpr std::size_t queue_limit = 256 * 1024;

[[noreturn]] void fail(const char* label, int code) {
    throw std::system_error(code, std::system_category(), label);
}
void close_socket(SOCKET& socket) {
    if (socket != INVALID_SOCKET) closesocket(socket);
    socket = INVALID_SOCKET;
}
void nonblocking(SOCKET socket) {
    u_long yes = 1;
    if (ioctlsocket(socket, FIONBIO, &yes)) fail("Set plugin socket nonblocking", WSAGetLastError());
}
std::string new_token() {
    std::array<UCHAR, 16> random;
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Cannot generate plugin connection token");
    constexpr char hex[] = "0123456789abcdef";
    std::string token;
    for (auto n : random) {
        token += hex[n >> 4];
        token += hex[n & 15];
    }
    return token;
}
std::wstring python_exe() {
    wchar_t path[32768];
    auto length = GetEnvironmentVariableW(L"PATH", path, 32768);
    wchar_t exe[32768];
    if (!length || length >= 32768) throw std::runtime_error("Missing Windows PATH");
    length = SearchPathW(path, L"python.exe", nullptr, 32768, exe, nullptr);
    if (!length || length >= 32768) throw std::runtime_error("Install Python 3 and add python.exe to PATH");
    return exe;
}
// Windows paths cannot contain quotes. Double terminal backslashes inside quotes.
std::wstring quoted_path(const std::filesystem::path& path) {
    auto value = std::filesystem::absolute(path).native();
    const auto end = value.find_last_not_of(L'\\');
    const auto slashes = end == std::wstring::npos ? value.size() : value.size() - end - 1;
    return L"\"" + value + std::wstring(slashes, L'\\') + L"\"";
}
} // namespace

struct MoeKoeProcess::Impl {
    SOCKET listener = INVALID_SOCKET;
    SOCKET client = INVALID_SOCKET;
    HANDLE process{}, job{};
    std::string token = new_token();
    bool authenticated = false;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(20);
    Bytes incoming, outgoing;
    bool peer_closed = false;

    Impl() {
        WSADATA wsa{};
        if (int result = WSAStartup(MAKEWORD(2, 2), &wsa)) fail("Start Winsock", result);
    }
    ~Impl() {
        close_socket(client);
        close_socket(listener);
        if (job) CloseHandle(job);  // Kill child and descendants even after an abnormal disconnect.
        if (process) {
            WaitForSingleObject(process, 250);
            CloseHandle(process);
        }
        WSACleanup();
    }

    unsigned listen_port() {
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET) fail("Create plugin listener", WSAGetLastError());
        BOOL yes = TRUE;
        if (setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&yes), sizeof(yes)))
            fail("Reserve plugin listener", WSAGetLastError());
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) || listen(listener, 2))
            fail("Listen for plugin", WSAGetLastError());
        nonblocking(listener);
        int length = sizeof(local);
        if (getsockname(listener, reinterpret_cast<sockaddr*>(&local), &length))
            fail("Read plugin port", WSAGetLastError());
        return ntohs(local.sin_port);
    }
    void launch(const std::filesystem::path& bridge, const std::filesystem::path& source, bool demo) {
        if (!std::filesystem::is_regular_file(bridge) || !std::filesystem::is_regular_file(source / "run.py"))
            throw std::runtime_error("MoeKoeOsc needs its bridge.py and a source folder containing run.py");
        auto exe = python_exe();
        auto args = quoted_path(exe) + L" -B -X utf8 -u " + quoted_path(bridge) +
            L" --source " + quoted_path(source) + L" --port " + std::to_wstring(listen_port()) +
            L" --token " + std::wstring(token.begin(), token.end()) + (demo ? L" --demo" : L"");
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) fail("Create plugin job", GetLastError());
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            fail("Configure plugin job", GetLastError());
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, FALSE,
                            CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child))
            fail("Start Python for MoeKoeOsc", GetLastError());
        process = child.hProcess;
        if (!AssignProcessToJobObject(job, process) || ResumeThread(child.hThread) == DWORD(-1)) {
            auto err = GetLastError();
            TerminateProcess(process, 1);
            CloseHandle(child.hThread);
            fail("Start managed plugin process", err);
        }
        CloseHandle(child.hThread);
    }

    void discard_client() {
        close_socket(client);
        incoming.clear();
        peer_closed = false;
    }
    void accept_client() {
        if (client != INVALID_SOCKET) return;
        client = accept(listener, nullptr, nullptr);
        if (client != INVALID_SOCKET) nonblocking(client);
        else if (WSAGetLastError() != WSAEWOULDBLOCK) fail("Accept plugin connection", WSAGetLastError());
    }
    void write_pending() {
        if (outgoing.empty()) return;
        auto sent = send(client, reinterpret_cast<const char*>(outgoing.data()),
                         static_cast<int>(outgoing.size()), 0);
        if (sent == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) return;
            fail("Send avatar events to plugin", WSAGetLastError());
        }
        outgoing.erase(outgoing.begin(), outgoing.begin() + sent);
    }
    void read_frames(std::vector<PluginFrame>& frames) {
        if (incoming.size() < 65536 && !peer_closed) {
            std::array<char, 65536> chunk;
            int count = recv(client, chunk.data(), static_cast<int>(chunk.size()), 0);
            if (count > 0) incoming.insert(incoming.end(), chunk.data(), chunk.data() + count);
            if (!count) peer_closed = true;
            if (count < 0 && WSAGetLastError() != WSAEWOULDBLOCK) {
                if (!authenticated) { discard_client(); return; }
                fail("Read plugin output", WSAGetLastError());
            }
        }
        std::size_t offset = 0;
        while (incoming.size() - offset >= 4 && frames.size() < 128) {
            const auto p = incoming.data() + offset;
            auto size = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
                        (std::uint32_t(p[2]) << 8) | p[3];
            if (!size || size > max_packet + 1 || (!authenticated && size != token.size() + 1)) {
                if (!authenticated) { discard_client(); return; }
                throw std::runtime_error("Invalid MoeKoeOsc plugin frame length");
            }
            if (incoming.size() - offset < 4 + size) break;
            char kind = char(p[4]);
            if (!authenticated) {
                if (kind != 'H' || !std::equal(token.begin(), token.end(), p + 5)) {
                    discard_client();
                    return;
                }
                authenticated = true;
                close_socket(listener);
            } else {
                if ((kind != 'F' && kind != 'O' && kind != 'S') ||
                    (kind == 'F' && size != 103) || (kind == 'O' && size < 2))
                    throw std::runtime_error("Invalid MoeKoeOsc plugin message");
                frames.push_back({kind, Bytes(p + 5, p + 4 + size)});
            }
            offset += 4 + size;
        }
        incoming.erase(incoming.begin(), incoming.begin() + offset);
        if (peer_closed && frames.empty()) {
            if (!authenticated) discard_client();
            else throw std::runtime_error("MoeKoeOsc plugin disconnected");
        }
    }
    std::vector<PluginFrame> poll() {
        std::vector<PluginFrame> frames;
        if (!authenticated) {
            if (Clock::now() >= deadline) throw std::runtime_error("MoeKoeOsc plugin startup timed out");
            accept_client();
        }
        if (client != INVALID_SOCKET) {
            read_frames(frames);
            if (authenticated && !peer_closed) write_pending();
        }
        if (frames.empty() && WaitForSingleObject(process, 0) == WAIT_OBJECT_0) {
            DWORD code{};
            GetExitCodeProcess(process, &code);
            throw std::runtime_error("MoeKoeOsc plugin exited (code " + std::to_string(code) + ")");
        }
        return frames;
    }
};

MoeKoeProcess::MoeKoeProcess() = default;
MoeKoeProcess::~MoeKoeProcess() = default;
bool MoeKoeProcess::running() const noexcept { return bool(impl_); }
void MoeKoeProcess::stop() noexcept {
    if (impl_) {
        close_socket(impl_->client);
        WaitForSingleObject(impl_->process, 150);
        impl_.reset();
    }
}
void MoeKoeProcess::start(const std::filesystem::path& bridge, const std::filesystem::path& source, bool demo) {
    if (impl_) throw std::logic_error("MoeKoeOsc plugin is already running");
    auto next = std::make_unique<Impl>();
    next->launch(bridge, source, demo);
    impl_ = std::move(next);
}
std::vector<PluginFrame> MoeKoeProcess::poll() {
    if (!impl_) return {};
    try { return impl_->poll(); }
    catch (...) { impl_.reset(); throw; }
}
void MoeKoeProcess::inbound(std::span<const std::uint8_t> packet) {
    if (!impl_ || !impl_->authenticated || packet.empty() || packet.size() > max_packet) return;
    auto& queue = impl_->outgoing;
    if (queue.size() + packet.size() + 5 > queue_limit) return;
    auto n = static_cast<std::uint32_t>(packet.size() + 1);
    queue.insert(queue.end(), {std::uint8_t(n >> 24), std::uint8_t(n >> 16),
                               std::uint8_t(n >> 8), std::uint8_t(n), 'I'});
    queue.insert(queue.end(), packet.begin(), packet.end());
}
} // namespace host
