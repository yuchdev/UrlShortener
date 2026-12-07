"""Shared utilities for Stage 1 integration test executables."""

import http.client
import os
import subprocess
import time


def find_server_path():
    """Resolve server binary path from environment or common build locations."""
    env_bin = os.environ.get("SIMPLE_HTTP_BIN")
    if env_bin and os.path.exists(env_bin):
        return env_bin

    script_dir = os.path.dirname(os.path.abspath(__file__))
    candidates = [
        os.path.abspath(os.path.join(script_dir, "..", "..", "build", "url_shortener")),
        os.path.abspath(os.path.join(script_dir, "..", "..", "cmake-build-debug", "url_shortener")),
        os.path.abspath(os.path.join(script_dir, "..", "..", "cmake-build-release", "url_shortener")),
    ]
    for candidate in candidates:
        if os.path.exists(candidate):
            return candidate
    raise RuntimeError("Server executable not found")


class ServerHarness:
    """Lifecycle helper for launching/shutting down server per integration test executable."""

    def __init__(self, args):
        self.args = args
        self.process = None

    def _http_port(self):
        """Extract the public --http-port value from the launch args, if any."""
        for i, arg in enumerate(self.args):
            if arg == "--http-port" and i + 1 < len(self.args):
                try:
                    return int(self.args[i + 1])
                except ValueError:
                    return None
        return None

    def _ready(self, port):
        """True once the public listener answers GET /healthz with 200."""
        try:
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=0.5)
            conn.request("GET", "/healthz")
            res = conn.getresponse()
            res.read()
            conn.close()
            return res.status == 200
        except (ConnectionRefusedError, OSError):
            return False

    def start(self):
        self.process = subprocess.Popen(
            [find_server_path()] + self.args,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        # Readiness is polled against the public /healthz endpoint instead of a
        # fixed sleep: under parallel CTest load a blind 1.5 s wait raced the
        # listener bind and intermittently produced connection-refused failures
        # (the server had been launched but was not yet accepting). We poll up
        # to ~15 s and fail fast if the process exits early.
        port = self._http_port()
        if port is None:
            # No public listener to poll (e.g. stdio/CLI/admin-only modes). We
            # cannot wait on /healthz, but we must still fail fast if the process
            # died on startup rather than returning blindly. Give it a short,
            # bounded settle window (no long blind sleep) and check poll()
            # throughout, including once more right before returning.
            settle_deadline = time.time() + 0.5
            while time.time() < settle_deadline:
                if self.process.poll() is not None:
                    raise RuntimeError(
                        f"Server failed to start (exit code {self.process.returncode})"
                    )
                time.sleep(0.05)
            if self.process.poll() is not None:
                raise RuntimeError(
                    f"Server failed to start (exit code {self.process.returncode})"
                )
            return

        deadline = time.time() + 15.0
        while time.time() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(
                    f"Server failed to start (exit code {self.process.returncode})"
                )
            if self._ready(port):
                return
            time.sleep(0.05)
        raise RuntimeError(
            f"Server did not become ready on port {port} within the timeout"
        )

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            self.process.wait(timeout=5)


def request(port, method, path, body=None, headers=None):
    """Issue HTTP request and return status, payload body, response object."""
    conn = http.client.HTTPConnection("localhost", port)
    conn.request(method, path, body=body, headers=headers or {})
    res = conn.getresponse()
    payload = res.read().decode("utf-8")
    conn.close()
    return res.status, payload, res
