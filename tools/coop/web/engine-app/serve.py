# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Serve the game built for WebAssembly on this machine alone.

Serves build-web/engine-app/site (tools/coop/web/engine-app/build.sh) on
127.0.0.1 with the two headers that isolate the page from other origins
(Cross-Origin-Opener-Policy and Cross-Origin-Embedder-Policy): without them
the browser gives the page no shared memory, and the game's threads cannot
start. Nothing is listened for on other addresses.

    python3 tools/coop/web/engine-app/serve.py [--port 8790] [--site DIR]
"""

import argparse
import functools
import http.server
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
SITE = ROOT / "build-web" / "engine-app" / "site"


class IsolatedHandler(http.server.SimpleHTTPRequestHandler):
    """Static files with the isolation headers, never cached."""

    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".wasm": "application/wasm",
        ".js": "text/javascript",
        ".data": "application/octet-stream",
    }

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, format, *args):
        pass


def make_server(site, port):
    """A server for site on 127.0.0.1; port 0 takes a free one."""
    handler = functools.partial(IsolatedHandler, directory=str(site))
    return http.server.ThreadingHTTPServer(("127.0.0.1", port), handler)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", type=int, default=8790)
    parser.add_argument("--site", type=Path, default=SITE)
    args = parser.parse_args()
    if not (args.site / "open-annihilation.wasm").is_file():
        raise SystemExit(
            f"{args.site} holds no game; run tools/coop/web/engine-app/build.sh"
        )
    server = make_server(args.site, args.port)
    print(f"Open http://127.0.0.1:{server.server_address[1]}/ in Chrome or Edge")
    server.serve_forever()


if __name__ == "__main__":
    main()
