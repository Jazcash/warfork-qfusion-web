#!/usr/bin/env python3
"""Static dev server for the browser build: no caching, correct wasm MIME type.

Usage: serve.py [dir] [port]   (defaults: ~/warfork/build-web/www 8080)
"""
import http.server
import os
import sys

root = sys.argv[1] if len(sys.argv) > 1 else os.path.expanduser('~/warfork/build-web/www')
port = int(sys.argv[2]) if len(sys.argv) > 2 else 8080


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map,
                      '.wasm': 'application/wasm', '.js': 'text/javascript', '.data': 'application/octet-stream'}

    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=root, **kwargs)

    def end_headers(self):
        self.send_header('Cache-Control', 'no-store')
        super().end_headers()

    def log_message(self, fmt, *args):
        pass


http.server.ThreadingHTTPServer(('0.0.0.0', port), Handler).serve_forever()
