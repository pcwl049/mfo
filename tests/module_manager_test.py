"""Exercise the Windows module manager as a real CLI, with isolated data."""
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading


def manifest(path, ident, version="1.0", name="外部模块"):
    data = {"schema": 1, "id": ident, "name": name, "version": version,
            "enabled": False, "routes": []}
    path.write_text(json.dumps(data, ensure_ascii=False) + "\n", encoding="utf-8")
    return path.read_bytes()


def status_checks(exe):
    class Endpoint(BaseHTTPRequestHandler):
        def do_GET(self):
            seen.append(self.path)
            self.send_response(code)
            if code == 302:
                self.send_header("Location", "/other")
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    snapshot = {"schema": 1, "revision": 3, "modules": [
        {"id": "one", "name": "命名", "version": "1.0", "enabled": True, "path": "one.json"}
    ], "issues": [{"path": "two.json", "message": "invalid", "retained": False}], "error": ""}
    with HTTPServer(("127.0.0.1", 0), Endpoint) as server:
        cmd = [str(exe), "status", str(server.server_port)]
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            for code, document, success in (
                (200, snapshot, True),
                (200, {**snapshot, "modules": [{"id": "one"}]}, False),
                (200, {"NAME": "unrelated HTTP service"}, False),
                (302, snapshot, False),
            ):
                seen = []
                body = json.dumps(document, ensure_ascii=False).encode("utf-8")
                result = subprocess.run(cmd, capture_output=True, timeout=8)
                assert seen == ["/?MODULES"] and (result.returncode == 0) == success
                if success:
                    assert json.loads(result.stdout) == snapshot
                else:
                    assert result.stderr and not result.stdout
        finally:
            server.shutdown()
            worker.join()
    unreachable = subprocess.run(cmd, capture_output=True, timeout=8)
    assert unreachable.returncode != 0 and unreachable.stderr

def exercise(exe, root):
    status_checks(exe)
    modules = root / "安装目录"
    settings = root / "独立配置" / "settings.json"
    base = [str(exe), "--modules", str(modules), "--config", str(settings)]

    def run(*args, ok=True):
        r = subprocess.run([*base, *map(str, args)], capture_output=True, timeout=8)
        output = (r.stdout + r.stderr).decode("utf-8", "replace")
        assert (r.returncode == 0) == ok, (args, r.returncode, output)
        if not ok:
            assert output.strip(), args
        return output

    source = root / "源文件.json"
    original = manifest(source, "alpha")
    run("validate", source)
    assert not modules.exists() and not settings.exists()
    assert run("list") == ""
    run("install", source)
    installed, = modules.glob("*.json")
    assert installed.read_bytes() == original
    run("install", source, ok=False)
    assert installed.read_bytes() == original
    custom = modules / "用户自选名.json"
    installed.rename(custom)
    settings.parent.mkdir(parents=True)
    settings.write_text(json.dumps({"schema": 1, "enabled": {"absent": True}, "theme": "dark"}))
    run("enable", "alpha")
    assert "alpha\tenabled\t外部模块\t1.0" in run("list")
    assert json.loads(settings.read_bytes()) == {
        "schema": 1, "enabled": {"absent": True, "alpha": True}, "theme": "dark"}
    run("disable", "alpha")
    updated = manifest(source, "alpha", "2.3")
    run("update", source)
    assert custom.read_bytes() == updated and not installed.exists()
    assert "alpha\tdisabled\t外部模块\t2.3" in run("list")

    source.write_text('{"schema":99}', encoding="utf-8")
    run("validate", source, ok=False)
    run("update", source, ok=False)
    assert custom.read_bytes() == updated
    manifest(source, "renamed")
    run("update", source, ok=False)
    run("remove", "../用户自选名", ok=False)
    assert custom.read_bytes() == updated
    other = modules / "module-renamed.json"
    other.write_text("unrelated, invalid JSON", encoding="utf-8")
    assert "module-renamed.json" in run("list", ok=False)
    run("install", source, ok=False)
    assert other.read_text() == "unrelated, invalid JSON"
    duplicate = modules / "duplicate.json"
    duplicate.write_bytes(updated)
    run("remove", "alpha", ok=False)
    assert duplicate.read_bytes() == updated and custom.read_bytes() == updated
    duplicate.unlink()
    run("remove", "alpha")
    assert not custom.exists() and other.read_text() == "unrelated, invalid JSON"
    assert json.loads(settings.read_bytes())["enabled"]["absent"]

    manifest(source, "race")
    processes = [subprocess.Popen([*base, "install", str(source)], stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE) for _ in range(2)]
    for p in processes:
        p.communicate(timeout=8)
    assert sorted(p.returncode for p in processes) == [0, 1]
    assert not list(modules.glob("*.tmp"))
    assert (modules / "module-race.json").read_bytes() == source.read_bytes()

    # Separate catalogues bypass the catalogue mutex but share settings, as
    # do desktop and CLI processes toggling different IDs simultaneously.
    commands = []
    for n in range(4):
        directory = root / f"catalog-{n}"
        directory.mkdir()
        ident = f"shared-{n}"
        manifest(directory / "one.json", ident)
        commands.append([str(exe), "--modules", str(directory), "--config", str(settings), "enable", ident])
    writers = [subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE) for cmd in commands]
    for writer in writers:
        _, error = writer.communicate(timeout=8)
        assert writer.returncode == 0, error
    flags = json.loads(settings.read_bytes())["enabled"]
    assert flags["absent"] and all(flags[f"shared-{n}"] for n in range(4))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="vrchat-module-cli-") as tmp:
        exercise(Path(sys.argv[1]).resolve(strict=True), Path(tmp))
    print("Module management CLI checks passed.")
