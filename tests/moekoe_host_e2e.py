"""Opt-in packaged host + installed MoeKoeOsc demo test, isolated to loopback."""
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

LOCAL = "127.0.0.1"
PARAM = "/avatar/parameters/"


def padded_string(text):
    data = text.encode("ascii") + b"\0"
    return data + bytes(-len(data) % 4)


def osc(address, tag, payload=b""):
    return padded_string(address) + padded_string("," + tag) + payload


def messages(packet):
    if packet.startswith(b"#bundle\0"):
        assert packet[8:16] == struct.pack(">Q", 1), "Expected immediate OSC bundle"
        pos = 16
        while pos < len(packet):
            size, = struct.unpack_from(">I", packet, pos)
            pos += 4
            assert 0 < size <= len(packet) - pos
            yield from messages(packet[pos:pos + size])
            pos += size
        return
    end = packet.index(0)
    address = packet[:end].decode("ascii")
    pos = (end + 4) & ~3
    end = packet.index(0, pos)
    yield address, packet[pos:end], packet[(end + 4) & ~3:]


def close_desktop(proc):
    if proc.poll() is not None:
        return
    user32 = ctypes.windll.user32
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user32.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    user32.EnumWindows.argtypes = (callback, wintypes.LPARAM)

    @callback
    def close(hwnd, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        if pid.value == proc.pid:
            user32.PostMessageW(hwnd, 0x10, 0, 0)  # WM_CLOSE
        return True

    try:
        user32.EnumWindows(close, 0)
        proc.wait(timeout=4)
    except subprocess.TimeoutExpired:
        proc.kill()
    finally:
        if proc.poll() is None:
            proc.kill()
        proc.wait(timeout=4)


def exercise(exe, original_modules, source, tmp):
    fixtures = tmp / "modules"
    shutil.copytree(original_modules, fixtures)
    mapping_path = fixtures / "hyperform.json"
    mapping = json.loads(mapping_path.read_text(encoding="utf-8"))
    mapping["routes"] = [{"state": "osc:" + PARAM + "Blend94", "face": "TongueSquish", "priority": 10}]
    mapping_path.write_text(json.dumps(mapping), encoding="utf-8")

    local_appdata = tmp / "appdata"
    settings = local_appdata / "VRChatOscHost"
    settings.mkdir(parents=True)
    (settings / "settings.json").write_text(json.dumps({
        "schema": 1, "enabled": {"moekoe": True, "hyperform": True}
    }), encoding="utf-8")
    (settings / "moekoe-source.txt").write_text(str(source), encoding="utf-8")

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.bind((LOCAL, 0))
        peer.settimeout(.15)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as ephemeral:
            ephemeral.bind((LOCAL, 0))
            host = ephemeral.getsockname()
        args = [str(exe), "--modules", str(fixtures), "--listen", str(host[1]),
                "--target", str(peer.getsockname()[1]), "--moekoe-demo"]
        proc = subprocess.Popen(args, cwd=tmp, env={**os.environ, "LOCALAPPDATA": str(local_appdata)})
        try:
            probe = None
            vs = set()
            merged = replied = active = False
            deadline = time.monotonic() + 25
            next_capability = 0.0
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError(f"Host exited early: {proc.returncode}")
                if time.monotonic() >= next_capability:
                    peer.sendto(osc("/avatar/avatarfullfacetracking", "T"), host)
                    peer.sendto(osc(PARAM + "Blend94", "i", struct.pack(">i", 173)), host)
                    next_capability = time.monotonic() + .35
                try:
                    wire, origin = peer.recvfrom(65535)
                except (socket.timeout, ConnectionResetError):
                    continue
                assert origin == host, f"Expected host-owned UDP source, got {origin}"
                for address, tags, data in messages(wire):
                    if address == PARAM + "Ktv/Probe":
                        assert tags in (b",T", b",F")
                        probe = tags == b",T"
                    elif address.startswith(PARAM + "VS_"):
                        assert tags in (b",T", b",F")
                        vs.add(address[len(PARAM):])
                        active |= address == PARAM + "VS_Active" and tags == b",T"
                    elif address == "/tracking/face/v1":
                        assert tags == b",b" and len(wire) == 132 and len(data) == 108
                        assert data[:4] == struct.pack(">I", 102) and data[-2:] == b"\0\0"
                        blob = data[4:-2]
                        merged |= blob[94] == 173 and blob[10] != 0 and any(blob[14:94])
                    elif address == PARAM + "Ktv/D0":
                        assert replied and wire.startswith(b"#bundle\0") and tags == b",i"
                        assert len(data) == 4 and 0 <= struct.unpack(">i", data)[0] <= 255
                        return
                if probe is not None and merged and active and vs >= {"VS_Active", "VS_CommitToggle", "VS_ClearTrigger"}:
                    peer.sendto(osc(PARAM + "Ktv/Protocol", "i", struct.pack(">i", 6 + 128 * probe)), host)
                    replied = True
                    probe = None
            raise AssertionError(f"No KTV V6 data after probe={probe}, reply={replied}, merged={merged}, VS={vs}, active={active}")
        finally:
            close_desktop(proc)


if __name__ == "__main__":
    if not os.environ.get("MOEKOE_SOURCE"):
        print("Set MOEKOE_SOURCE to the installed MoeKoeOsc folder to run this test.")
        sys.exit(77)
    exe, modules = map(Path, sys.argv[1:])
    source = Path(os.environ["MOEKOE_SOURCE"]).resolve(strict=True)
    if not (source / "run.py").is_file():
        raise FileNotFoundError(source / "run.py")
    with tempfile.TemporaryDirectory(prefix="moekoe-host-loopback-") as temp:
        exercise(exe.resolve(strict=True), modules.resolve(strict=True), source, Path(temp))
    print("MoeKoeOsc demo: UDP source, V6 handshake/data, voxel controls and merged 102-byte frame passed.")
