"""Bridge framing tests; set MOEKOE_SOURCE to exercise the installed player in demo mode."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import time
import unittest

BRIDGE = Path(__file__).resolve().parents[1] / "plugins" / "moekoe" / "bridge.py"
sys.path.insert(0, str(BRIDGE.parent))
import bridge


def receive_frame(peer):
    size, = struct.unpack(">I", bridge.read_exact(peer, 4))
    body = bridge.read_exact(peer, size)
    return body[:1], body[1:]


class BridgeTests(unittest.TestCase):
    def test_outputs_and_fragmented_input(self):
        local, peer = socket.socketpair()
        with local, peer:
            channel = bridge.Channel(local)
            outlet = bridge.OscOutlet(channel)
            values = bytes(range(102))
            wire = bridge.FACE_HEADER + values + b"\x00\x00"
            outlet.sendto(wire, None)
            self.assertEqual(receive_frame(peer), (b"F", values))
            with self.assertRaises(ValueError):
                outlet.sendto(wire[:-1], None)
            bundle = b"#bundle\x00" + bytes(8)
            outlet.sendto(bundle, None)
            self.assertEqual(receive_frame(peer), (b"O", bundle))
            framed = struct.pack(">I", len(bundle) + 1) + b"I" + bundle
            for byte in framed:
                peer.sendall(bytes([byte]))
            self.assertEqual(channel.incoming(), bundle)

    @unittest.skipUnless(os.environ.get("MOEKOE_SOURCE"), "set MOEKOE_SOURCE to installed player")
    def test_installed_demo_switches_from_voxels_to_v6(self):
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            listener.settimeout(8)
            cmd = [sys.executable, "-B", "-X", "utf8", "-u", str(BRIDGE),
                   "--source", os.environ["MOEKOE_SOURCE"], "--port", str(listener.getsockname()[1]),
                   "--token", "test-handshake", "--demo"]
            child = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            try:
                with listener.accept()[0] as peer:
                    peer.settimeout(8)
                    self.assertEqual(receive_frame(peer), (b"H", b"test-handshake"))
                    observed = set()
                    deadline = time.monotonic() + 8
                    while time.monotonic() < deadline and observed != {"probe", "voxel", "face"}:
                        kind, data = receive_frame(peer)
                        if kind == b"F" and len(data) == 102 and any(data):
                            observed.add("face")
                        elif kind == b"O" and b"/avatar/parameters/Ktv/Probe\0" in data:
                            observed.add("probe")
                        elif kind == b"O" and b"/avatar/parameters/VS_Active\0" in data:
                            observed.add("voxel")
                    self.assertEqual(observed, {"probe", "voxel", "face"})
                    addr = b"/avatar/parameters/Ktv/Protocol\x00"
                    ack = addr + bytes(-len(addr) % 4) + b",i\0\0" + struct.pack(">i", 134)
                    peer.sendall(struct.pack(">I", len(ack) + 1) + b"I" + ack)
                    deadline = time.monotonic() + 8
                    while time.monotonic() < deadline:
                        kind, data = receive_frame(peer)
                        if kind == b"O" and b"/avatar/parameters/Ktv/D0\0" in data:
                            self.assertTrue(data.startswith(b"#bundle\0"))
                            break
                    else:
                        self.fail("V6 handshake did not enable the KTV bus")
                logs, _ = child.communicate(timeout=8)
                self.assertEqual(child.returncode, 0, logs.decode("utf-8", "replace"))
            finally:
                if child.poll() is None:
                    child.kill()
                child.communicate()


if __name__ == "__main__":
    unittest.main()
