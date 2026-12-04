"""Run the user's installed MoeKoeOsc player with all avatar I/O owned by the host."""
import argparse
import socket
import struct
import sys
import threading
from pathlib import Path
from types import SimpleNamespace


MAX_PACKET = 65507
FACE_ADDRESS = b"/tracking/face/v1\0"
FACE_HEADER = FACE_ADDRESS.ljust(20, b"\0") + b",b\0\0" + struct.pack(">I", 102)


def read_exact(stream, count):
    data = bytearray()
    while len(data) < count:
        part = stream.recv(count - len(data))
        if not part:
            raise EOFError("Host disconnected")
        data.extend(part)
    return bytes(data)


class Channel:
    def __init__(self, stream):
        self.stream = stream
        self.lock = threading.Lock()
        self.closed = threading.Event()

    def send(self, kind, data):
        with self.lock:
            if self.closed.is_set():
                return
            try:
                self.stream.sendall(struct.pack(">I", 1 + len(data)) + kind + data)
            except OSError:
                self.closed.set()
                # Wake the read loop so the director and music-source process exit.
                try:
                    self.stream.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass

    def incoming(self):
        size, = struct.unpack(">I", read_exact(self.stream, 4))
        if size < 2 or size > MAX_PACKET + 1:
            raise ValueError("Invalid host frame length")
        body = read_exact(self.stream, size)
        if body[:1] != b"I":
            raise ValueError("Unexpected host frame type")
        return body[1:]


class OscOutlet:
    """Only the two legacy avatar transports receive this sendto-compatible object."""
    def __init__(self, channel):
        self.channel = channel

    def sendto(self, wire, _destination):
        if wire.startswith(FACE_ADDRESS):
            if len(wire) != 132 or not wire.startswith(FACE_HEADER) or wire[-2:] != b"\0\0":
                raise ValueError("Invalid legacy face frame")
            self.channel.send(b"F", wire[28:130])
        else:
            self.channel.send(b"O", wire)
        return len(wire)

    def close(self):
        pass  # The director closes each outlet; the shared TCP stream belongs to main.


def run_player(source, channel, demo):
    if not (source / "run.py").is_file():
        raise ValueError("Select the MoeKoeOsc source directory containing run.py")
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(source))
    import run as app
    import player
    import voxel_bridge
    from menu_listener import parse_osc

    def new_outlet(family, kind):
        if (family, kind) != (socket.AF_INET, socket.SOCK_DGRAM):
            raise ValueError("Unexpected OSC socket type")
        return OscOutlet(channel)

    # Replace each module's imported name, never socket.socket on the stdlib module.
    # MoeKoeMusic WebSocket, SMTC and the lyric API keep their normal transports.
    osc_socket = SimpleNamespace(AF_INET=socket.AF_INET, SOCK_DGRAM=socket.SOCK_DGRAM,
                                 socket=new_outlet)
    app.ktv.common.socket = osc_socket
    voxel_bridge.socket = osc_socket
    # Deliberately omit logger.setup(), which writes/rotates moeosc.log in Unity Assets.
    config = app.load_config()
    music = None if demo else app.make_source(config)
    def report(message):
        app.logger.log(message)
        if message.startswith(("V6头像已确认", "头像协议为", "未检测到V6木框", "歌词就绪", "歌词加载失败", "采集失败")):
            channel.send(b"S", str(message)[:120].encode("utf-8"))

    director = player.Director(config, music, log=report)
    menu = {}
    try:
        director.start()
        if demo:
            director.demo()
        channel.send(b"S", b"MoeKoeOsc demo ready" if demo else b"MoeKoeOsc player ready")
        while not channel.closed.is_set():
            packet = channel.incoming()
            try:
                messages = parse_osc(packet)
            except (IndexError, ValueError, struct.error):
                continue
            for address, value in messages:
                if address == "/avatar/change" and isinstance(value, str):
                    menu.clear()
                    director.on_avatar_change()
                elif address == "/avatar/parameters/Ktv/Protocol" and type(value) is int:
                    director.on_protocol(value)
                elif address.startswith("/avatar/parameters/Ktv/"):
                    key = address.removeprefix("/avatar/parameters/Ktv/")
                    if key in {"Show", "Anchor", "Mode", "Layout", "Warm", "Control"} and menu.get(key) != value:
                        menu[key] = value
                        app.logger.log(f"菜单输出: Ktv/{key} = {value}")
    except (EOFError, ConnectionError):
        channel.closed.set()
    finally:
        director.stop()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--token", required=True)
    parser.add_argument("--demo", action="store_true")
    args = parser.parse_args()
    with socket.create_connection(("127.0.0.1", args.port), timeout=5) as stream:
        stream.settimeout(None)
        stream.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        channel = Channel(stream)
        channel.send(b"H", args.token.encode("ascii"))
        try:
            run_player(args.source.resolve(), channel, args.demo)
        except (EOFError, ConnectionResetError, ConnectionAbortedError):
            return
        except Exception as exc:
            channel.send(b"S", str(exc).encode("utf-8")[:512])
            raise


if __name__ == "__main__":
    main()
