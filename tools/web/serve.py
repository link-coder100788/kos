#!/usr/bin/env python3
"""Serves the KOS web demo (build/web) on http://127.0.0.1:8080/ with the
headers that make the page cross-origin isolated, which QEMU's threads
(SharedArrayBuffer) need. Usage: serve.py [dir] [port]."""

import functools
import http.server
import sys


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".js": "text/javascript",
        ".mjs": "text/javascript",
        ".wasm": "application/wasm",
    }

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-cache")
        super().end_headers()


def main():
    directory = sys.argv[1] if len(sys.argv) > 1 else "."
    port = int(sys.argv[2]) if len(sys.argv) > 2 else 8080
    handler = functools.partial(Handler, directory=directory)
    with http.server.ThreadingHTTPServer(("127.0.0.1", port), handler) as server:
        print(f"KOS web demo: http://127.0.0.1:{port}/  (Ctrl+C stops)")
        server.serve_forever()


if __name__ == "__main__":
    main()
