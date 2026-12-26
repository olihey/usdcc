"""usdcc_download() (cmake/modules/UsdccDownload.cmake), run by `cmake -P` against a server on
localhost: a download that works, one that works after errors, one that never does, and a
file with the wrong SHA-256."""

import hashlib
import os
import subprocess
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

MODULE = Path(__file__).resolve().parents[1] / "cmake/modules/UsdccDownload.cmake"
CONTENT = b"what is downloaded\n"
SHA256 = hashlib.sha256(CONTENT).hexdigest()

# The version is the top-level CMakeLists.txt's. Without one, CMake 3 runs a script with its
# oldest policies, and CMP0012's has if("true") look for a variable of that name: CI isn't seen.
SCRIPT = """
cmake_minimum_required(VERSION 3.21)
include("${MODULE}")
usdcc_download(ok NAME "a thing" URL "${URL}" FILE "${FILE}" SHA256 ${SHA256} WITHOUT "doing without.")
message(STATUS "result: ${ok}, required: ${USDCC_REQUIRE_DOWNLOADS}")
"""


class Server(HTTPServer):
    """Answers the first `failures` requests with an HTTP error, the others with CONTENT."""

    def __init__(self, failures):
        super().__init__(("127.0.0.1", 0), Handler)
        self.failures = failures
        self.requests = 0


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.server.requests += 1
        failed = self.server.requests <= self.server.failures
        body = b"an error page" if failed else CONTENT
        self.send_response(503 if failed else 200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class Download(unittest.TestCase):
    def download(self, failures=0, sha256=SHA256, ci="", options=("-DUSDCC_DOWNLOAD_PAUSES=0;0",)):
        """Runs SCRIPT, and sets what it printed, how often it asked and what it left."""
        server = Server(failures)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with tempfile.TemporaryDirectory() as folder:
                script, file = Path(folder, "test.cmake"), Path(folder, "downloaded")
                script.write_text(SCRIPT, encoding="utf-8")
                result = subprocess.run(
                    ["cmake", f"-DMODULE={MODULE.as_posix()}", f"-DURL=http://127.0.0.1:{server.server_port}/thing",
                     f"-DFILE={file.as_posix()}", f"-DSHA256={sha256}", *options, "-P", str(script)],
                    capture_output=True, text=True, timeout=60,
                    env={**os.environ, "CI": ci, "no_proxy": "127.0.0.1", "NO_PROXY": "127.0.0.1"})
                self.left = file.read_bytes() if file.exists() else None
        finally:
            server.shutdown()
            thread.join()
            server.server_close()
        self.requests = server.requests
        # CMake wraps its messages where it likes.
        self.output = " ".join((result.stdout + result.stderr).split())
        return result.returncode

    def test_success(self):
        self.assertEqual(self.download(), 0)
        self.assertIn("result: TRUE", self.output)
        self.assertEqual((self.requests, self.left), (1, CONTENT))

    def test_success_after_errors(self):
        self.assertEqual(self.download(failures=2, ci="true"), 0)
        self.assertIn("HTTP 503), trying again", self.output)
        self.assertIn("result: TRUE", self.output)
        self.assertEqual((self.requests, self.left), (3, CONTENT))

    def test_lasting_error_is_a_warning(self):
        self.assertEqual(self.download(failures=99), 0)
        self.assertIn("CMake Warning", self.output)
        self.assertIn("HTTP 503); doing without.", self.output)
        self.assertIn("result: FALSE, required: OFF", self.output)
        self.assertEqual((self.requests, self.left), (3, None))

    def test_lasting_error_stops_ci(self):
        self.assertNotEqual(self.download(failures=99, ci="true"), 0)
        self.assertIn("CMake Error", self.output)
        self.assertIn("Couldn't download a thing", self.output)
        self.assertNotIn("result:", self.output)
        self.assertEqual((self.requests, self.left), (3, None))

    def test_the_option_goes_before_ci(self):
        options = ["-DUSDCC_DOWNLOAD_PAUSES=0"]
        self.assertEqual(self.download(99, ci="true", options=[*options, "-DUSDCC_REQUIRE_DOWNLOADS=OFF"]), 0)
        self.assertNotEqual(self.download(99, options=[*options, "-DUSDCC_REQUIRE_DOWNLOADS=ON"]), 0)

    def test_wrong_hash_is_always_an_error(self):
        self.assertNotEqual(self.download(sha256="0" * 64), 0)
        self.assertIn("wrong SHA-256", self.output)
        self.assertNotIn("result:", self.output)
        self.assertEqual((self.requests, self.left), (1, None))


if __name__ == "__main__":
    unittest.main()
