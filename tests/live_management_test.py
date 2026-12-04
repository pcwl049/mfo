"""Exercise the released manager and backend over real OSC and OSCQuery sockets."""
import json
import os
import queue
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path


def message(address, value):
    raw = address.encode() + b"\0"
    return raw + bytes(-len(raw) % 4) + b",i\0\0" + struct.pack(">i", value)


def run(root, backend, manager):
    catalog = root / "modules"
    profile = root / "profile"
    config = profile / "VRChatOscHost/settings.json"
    source = root / "external.json"
    env = {**os.environ, "LOCALAPPDATA": str(profile)}
    no_proxy = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def write_source(version, address, destination, path=source):
        path.write_text(json.dumps(dict(schema=1, id="fixture", name="Fixture", version=version,
            enabled=True, routes=[{"state": "osc:" + address, "osc": destination}])), encoding="utf-8")

    def manage(*args):
        subprocess.run([manager, "--modules", catalog, "--config", config, *args],
                       capture_output=True, check=True, timeout=10, env=env)

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.bind(("127.0.0.1", 0))
        peer.settimeout(.45)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as chooser:
            chooser.bind(("127.0.0.1", 0))
            host = chooser.getsockname()
        proc = subprocess.Popen([backend, "--modules", catalog, "--listen", str(host[1]),
                                 "--target", str(peer.getsockname()[1])],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        lines = queue.Queue()
        def reader():
            for line in proc.stdout:
                lines.put(line.decode("utf-8", "replace"))
        threading.Thread(target=reader, daemon=True).start()
        def wait_for(fragment):
            deadline = time.monotonic() + 10
            seen = []
            while time.monotonic() < deadline:
                try:
                    line = lines.get(timeout=.2)
                except queue.Empty:
                    continue
                seen.append(line)
                if fragment in line:
                    return line
            raise AssertionError((fragment, seen, proc.poll()))

        def send(address, value):
            peer.sendto(message(address, value), host)
        def expect(address, value):
            assert peer.recvfrom(65535) == (message(address, value), host)
        def silent():
            try:
                unexpected = peer.recvfrom(65535)
            except socket.timeout:
                return
            raise AssertionError(unexpected)
        try:
            line = wait_for("modules: 0")
            http = int(re.search(r"HTTP (\d+)", line).group(1))
            base = f"http://127.0.0.1:{http}"
            write_source("1", "/control", "/out1")
            manage("install", source)
            wait_for("catalog 1")
            send("/control", 11)
            expect("/out1", 11)
            with no_proxy.open(base + "/control?ACCESS", timeout=2) as reply:
                assert json.load(reply)["ACCESS"] == 2

            manage("disable", "fixture")
            wait_for("catalog 2")
            send("/control", 12)
            silent()
            manage("enable", "fixture")
            wait_for("catalog 3")
            expect("/out1", 12)

            write_source("2", "/control2", "/out2")
            manage("update", source)
            wait_for("catalog 4")
            send("/control", 13)
            silent()
            send("/control2", 14)
            expect("/out2", 14)
            try:
                no_proxy.open(base + "/control", timeout=2)
            except urllib.error.HTTPError as error:
                assert error.code == 404
            else:
                raise AssertionError("Obsolete subscription survived update")

            installed, = catalog.glob("*.json")
            installed.write_text("{", encoding="utf-8")
            wait_for("using last valid version")
            status = subprocess.run([manager, "status", str(http)], capture_output=True, check=True, timeout=5)
            live = json.loads(status.stdout)
            assert live["modules"][0]["version"] == "2" and live["issues"][0]["retained"]
            send("/control2", 15)
            expect("/out2", 15)
            # A valid replacement recovers the same live process.
            write_source("3", "/control3", "/out3", installed)
            wait_for("catalog 6")
            send("/control3", 16)
            expect("/out3", 16)
            manage("remove", "fixture")
            wait_for("modules: 0")
            send("/control3", 17)
            silent()
            assert proc.poll() is None
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            proc.stdout.close()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="osc-module-management-") as temporary:
        run(Path(temporary), *[str(Path(arg).resolve()) for arg in sys.argv[1:]])
