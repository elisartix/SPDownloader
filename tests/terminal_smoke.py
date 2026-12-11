"""Offline Windows ConPTY and CLI smoke check.

Install test dependencies with: python -m pip install pywinpty pyte
Run from the project directory: python tests/terminal_smoke.py build/Release
"""

import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import zipfile

import pyte
from winpty import Backend, PtyProcess


def wait_for(predicate, seconds=15):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.06)
    raise AssertionError("Timed out waiting for expected state")


class Terminal:
    def __init__(self, args):
        self.pty = PtyProcess.spawn([str(item) for item in args], dimensions=(31, 112),
                                    backend=Backend.ConPTY)
        self.screen = pyte.Screen(112, 31)
        self.stream = pyte.Stream(self.screen)
        self.lock = threading.Lock()
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        try:
            while True:
                data = self.pty.read(65536)
                if not data:
                    return
                with self.lock:
                    self.stream.feed(data)
        except (EOFError, OSError):
            pass

    def send(self, keys):
        self.pty.write(keys)

    def resize(self, rows, columns):
        with self.lock:
            self.screen.resize(lines=rows, columns=columns)
        self.pty.setwinsize(rows, columns)

    def expect(self, fragment, seconds=15):
        def found():
            with self.lock:
                return any(fragment in line for line in self.screen.display)
        try:
            wait_for(found, seconds)
        except AssertionError as error:
            with self.lock:
                screen = "\n".join(self.screen.display)
            raise AssertionError(f"Expected {fragment!r}\n{screen}") from error

    def close(self):
        if self.pty.isalive():
            self.pty.terminate(force=True)
        self.reader.join(timeout=3)


def run(binary, root):
    fixture = bytes(range(256)) * (64 * 1024)
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, "w") as zip_file:
        zip_file.writestr("payload.bin", fixture)
    payload = archive.getvalue()
    digest = hashlib.md5(payload).hexdigest()
    requested_chunks = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            if self.path.startswith("/release-"):
                revision = self.path.removeprefix("/release-")
                manifest = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
                manifest["full_package"]["chunks"][0]["url"] = f"/chunk/{revision}"
                body = json.dumps(manifest).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            requested_chunks.append(self.path)
            start, end = 0, len(payload) - 1
            header = self.headers.get("Range")
            if header:
                first, last = header.split("=", 1)[1].split("-", 1)
                start, end = int(first), int(last) if last else end
            self.send_response(206 if header else 200)
            self.send_header("Content-Length", str(end - start + 1))
            self.send_header("Content-Range", f"bytes {start}-{end}/{len(payload)}")
            self.end_headers()
            try:
                for offset in range(start, end + 1, 128 * 1024):
                    self.wfile.write(payload[offset:min(offset + 128 * 1024, end + 1)])
                    self.wfile.flush()
                    time.sleep(0.04)
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        verify_cli(binary, root, server.server_port, payload, digest)
        verify_terminal(binary, root, payload, fixture)
        verify_archives(binary, root, server.server_port, requested_chunks)
    finally:
        server.shutdown()
        server.server_close()


def verify_cli(binary, root, port, payload, digest):
    manifest = root / "manifest.json"
    manifest.write_text(json.dumps({"version": "smoke-1", "full_package": {
        "chunk_count": 1, "chunks": [{"index": 1, "offset": 0, "size": len(payload),
        "full_md5": digest, "file_name": "fixture.zip.001", "url": f"http://127.0.0.1:{port}/chunk"}]}}),
        encoding="utf-8")
    game = root / "game.json"
    game.write_text(json.dumps({"appId": "fixture", "version": {"current": "smoke-1"}}), encoding="utf-8")
    out = root / "CLI Downloads \u00c9"
    out.mkdir()
    (out / "fixture.zip.001.c4.part0").write_bytes(payload[:1024 * 1024])
    args = ["--game-data", str(game), "--manifest", str(manifest), "--out", str(out), "--threads", "1", "--conns", "4"]

    command = [str(binary / "SPDownloader-cli.exe"), "download", *args]
    result = subprocess.run(command, capture_output=True, timeout=30)
    assert result.returncode == 0, result.stderr
    assert (out / "fixture.zip.001").read_bytes() == payload
    assert not list(out.glob("*.part*"))

    command = [str(binary / "SPDownloader.exe"), "info", "--json", *args]
    result = subprocess.run(command, capture_output=True, timeout=10, check=True)
    package = json.loads(result.stdout)
    assert package["totalBytes"] == len(payload) and package["chunkCount"] == 1
    print("PASS: CLI alias, Unicode output path, segmented resume, MD5, clean JSON")


def verify_terminal(binary, root, payload, fixture):
    data = root / "catalog"
    data.mkdir()
    manifest = root / "manifest.json"
    (data / "settings.ini").write_text(
        f"[catalog]\ncount=1\n[build0]\nname=Legacy Build\nversion=smoke-1\n"
        f"category=archive\nplatform=local\npath={manifest}\n[settings]\nprofile=1\nverify=1\n", encoding="utf-16")
    out = root / "TUI Downloads \u00c9"
    args = [binary / "SPDownloader.exe", "--data-dir", data]
    terminal = Terminal(args)
    try:
        terminal.expect("Legacy Build")
        terminal.send("\x1b[B")
        terminal.expect("› Epic Games")
        terminal.send("\x1bOQ")  # F2 (SS3)
        terminal.expect("Stable Builds")
        terminal.send("b")
        terminal.expect("Import Beta Manifest")
        terminal.send(str(manifest) + "\r")
        terminal.expect("Beta · smoke-1")
        terminal.send("o")
        terminal.expect("Location for chunks and partial segments.")
        terminal.send("\x15" + str(out) + "\r")  # Ctrl+U then replace the path.
        terminal.expect("Folder saved.")
        terminal.send("\r")
        terminal.expect("Complete.")
        terminal.expect("16.00 MiB")
        terminal.send("d")
        terminal.expect("Downloading")
        wait_for(lambda: any(part.stat().st_size for part in out.glob("*.part*")))
        terminal.send("\x03")  # Ctrl+C should stop the job and keep the dashboard running.
        terminal.expect("Stopped. Partial segments saved.")
        assert list(out.glob("*.part*")), "stop must preserve resume data"
        terminal.send("d")
        terminal.expect("100.0%", 25)
        terminal.expect("Complete.")
        assert (out / "fixture.zip.001").read_bytes() == payload
        assert not list(out.glob("*.part*"))
        terminal.send("v\x1b[D")  # Left wraps from Builds to Log.
        terminal.expect("[ok] fixture.zip.001")
        terminal.expect("Complete.")
        terminal.send("m")
        terminal.expect("merged into")
        terminal.expect("Complete.")
        assert (out / "full_package_smoke-1.zip").read_bytes() == payload

        if Path(r"C:\Program Files\7-Zip\7z.exe").is_file():
            terminal.send("x")
            wait_for(lambda: (out / "extracted" / "payload.bin").is_file())
            terminal.expect("Complete.")
            assert (out / "extracted" / "payload.bin").read_bytes() == fixture
            print("PASS: TUI extract with 7-Zip")

        terminal.send("\x1b[C\x1b[C")
        terminal.expect("Merge ZIP")
        terminal.send("\x1b[C")
        terminal.expect("› Download Folder")
        terminal.send("\x1b[B\r")  # Threads field.
        terminal.expect("Range:")
        terminal.send("\x1b[D6\x1b[3~\r")  # Edit with Left and Delete without leaving Settings.
        terminal.expect("› Threads")
        terminal.send("\x1b[C")
        terminal.expect("merged into")
        terminal.resize(18, 60)
        terminal.send("\t\t")
        terminal.expect("F Open")
        terminal.expect("› Download or Resume")
        terminal.send("q")
        wait_for(lambda: not terminal.pty.isalive())
    finally:
        terminal.close()

    ini = (data / "settings.ini").read_text(encoding="utf-16")
    assert str(out) in ini and "threads=6" in ini
    assert "Legacy Build" in ini and "Beta · smoke-1" in ini
    print("PASS: ConPTY navigation, resize, legacy catalog, beta import, settings, stop/resume, verify and merge")


def verify_archives(binary, root, port, requested_chunks):
    data = root / "history"
    args = [binary / "SPDownloader.exe", "menu", "--data-dir", data]
    for count, revision in enumerate(("old", "new"), 1):
        game = root / f"game-{revision}.json"
        game.write_text(json.dumps({
            "version": {"current": "smoke-1"},
            "fullPackageManifest": {"manifestFileUrl": f"release-{revision}"},
            "mainPackageCdnNodes": [f"http://127.0.0.1:{port}/"],
        }), encoding="utf-8")
        terminal = Terminal(args + ["--game-data", game])
        try:
            terminal.expect("› Global")
            terminal.send("\r")
            wait_for(lambda: len(list(data.glob("manifest-*.json"))) == count)
            terminal.expect("Complete.")
            terminal.send("q")
            wait_for(lambda: not terminal.pty.isalive())
        finally:
            terminal.close()

    terminal = Terminal(args)
    try:
        terminal.expect("› Global")
        terminal.send("\x1bOQ" * 3)  # Archive filter.
        terminal.expect("› Global · ")
        terminal.send("d")
        terminal.expect("Complete.")
        assert requested_chunks[-1] == "/chunk/old"
        terminal.send("\x1b[Bd")
        wait_for(lambda: requested_chunks[-1] == "/chunk/new")
        terminal.expect("Complete.")
        terminal.send("q")
        wait_for(lambda: not terminal.pty.isalive())
    finally:
        terminal.close()
    print("PASS: same-version snapshots remain selectable and use their saved CDN after restart")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="spdl-terminal-") as directory:
        run(Path(sys.argv[1]).resolve(), Path(directory))
