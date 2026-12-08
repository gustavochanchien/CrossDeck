#!/usr/bin/env python3
"""
Local preview server for the CrossInk Companion App.
Serves companion-app/ on http://127.0.0.1:8090/ with the exact same URL layout
as CrossPointWebServer (/, /app/*, /manifest.json, /apple-touch-icon.png).
"""
import http.server
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "companion-app"))
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8090


class CompanionHandler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".mjs": "application/javascript; charset=utf-8",
        ".js": "application/javascript; charset=utf-8",
        ".css": "text/css; charset=utf-8",
        ".svg": "image/svg+xml",
        ".json": "application/json; charset=utf-8",
        ".png": "image/png",
    }

    def translate_path(self, path):
        clean = path.split("?", 1)[0].split("#", 1)[0]
        if clean in ("/", "/send"):
            rel = "index.html"
        elif clean == "/manifest.json":
            rel = "manifest.json"
        elif clean == "/apple-touch-icon.png":
            rel = "apple-touch-icon.png"
        elif clean.startswith("/app/"):
            rel = clean[5:]
        elif clean == "/js/jszip.min.js":
            rel = "vendor/jszip.min.js"
        else:
            rel = clean.lstrip("/")
        return os.path.join(ROOT, rel)


if __name__ == "__main__":
    print(f"Serving CrossInk Companion preview at http://127.0.0.1:{PORT}/")
    http.server.ThreadingHTTPServer(("127.0.0.1", PORT), CompanionHandler).serve_forever()
