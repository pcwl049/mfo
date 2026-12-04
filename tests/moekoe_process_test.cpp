#include "moekoe_process.hpp"
#include <windows.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
using namespace host;
namespace fs = std::filesystem;
void check(bool ok, const char* label) {
    if (!ok) throw std::runtime_error(label);
}

void exercise(const fs::path& dir) {
    fs::create_directories(dir);
    std::ofstream(dir / "run.py") << "# Fixture source marker\n";
    auto bridge = dir / "bridge.py";
    std::ofstream(bridge) << R"py(import argparse, os, socket, struct, sys, time
p=argparse.ArgumentParser()
for k in ('source', 'port', 'token'):
    p.add_argument('--'+k)
p.add_argument('--demo', action='store_true')
a=p.parse_args()
if not a.demo: sys.exit(42)
s=socket.create_connection(('127.0.0.1', int(a.port)))
pack=lambda payload: struct.pack('!I',len(payload))+payload
s.sendall(pack(b'H'+a.token.encode()) + pack(b'S'+str(os.getpid()).encode()))
with s.makefile('rb') as f:
    n=struct.unpack('!I', f.read(4))[0]
    m=f.read(n)
    assert m == b'Ihello'
    out=pack(b'O'+m[1:])+pack(b'F'+bytes(range(102)))
    s.sendall(out[:2]); time.sleep(.015); s.sendall(out[2:])
    time.sleep(120)
)py";
    MoeKoeProcess child;
    child.start(bridge, dir, true);
    check(child.running(), "Python child did not start");
    auto deadline = std::chrono::steady_clock::now() + 8s;
    DWORD pid = 0;
    bool echoed = false, face = false;
    while (!face && std::chrono::steady_clock::now() < deadline) {
        for (const auto& f : child.poll()) {
            if (f.kind == 'S') {
                pid = std::stoul(std::string(f.data.begin(), f.data.end()));
                const std::vector<std::uint8_t> packet{'h','e','l','l','o'};
                child.inbound(packet);
            }
            if (f.kind == 'O') echoed = std::string(f.data.begin(), f.data.end()) == "hello";
            if (f.kind == 'F') face = f.data.size() == 102 && f.data[101] == 101;
        }
        std::this_thread::sleep_for(2ms);
    }
    check(pid && echoed && face, "Plugin handshake, inbound IPC or fragmented output failed");
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    check(proc != nullptr, "Cannot observe test child");
    child.stop();
    bool joined = WaitForSingleObject(proc, 2000) == WAIT_OBJECT_0;
    CloseHandle(proc);
    check(joined && !child.running(), "Plugin process survived stop");
    child.start(bridge, dir, false);
    bool reported = false;
    deadline = std::chrono::steady_clock::now() + 8s;
    while (!reported && std::chrono::steady_clock::now() < deadline) {
        try { child.poll(); }
        catch (const std::exception& e) { reported = std::string(e.what()).find("42") != std::string::npos; break; }
        std::this_thread::sleep_for(2ms);
    }
    check(reported && !child.running(), "Unexpected plugin exit not reported");
}
}
int main() {
    const auto path = fs::temp_directory_path() / ("moekoe ipc " + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    try { exercise(path); }
    catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        fs::remove_all(path);
        return 1;
    }
    fs::remove_all(path);
    return 0;
}
