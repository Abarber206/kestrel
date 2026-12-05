#!/usr/bin/env python3
"""Serve build/web locally and drive Kestrel in headless Chrome:
a touchscreen phone (real touch events) and a desktop with a mouse."""
import http.server
import os
import socketserver
import sys
import threading
import time
from functools import partial

from playwright.sync_api import sync_playwright

ROOT = sys.argv[1] if len(sys.argv) > 1 else "build/web"
OUT = sys.argv[2] if len(sys.argv) > 2 else "/tmp/web"


SERVED = {"bytes": 0, "ranges": 0}


class Quiet(http.server.SimpleHTTPRequestHandler):
    """Static files with HTTP Range support (like GitHub Pages)."""
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm"}

    def log_message(self, *a):
        pass

    def do_GET(self):
        rng = self.headers.get("Range")
        path = self.translate_path(self.path)
        if not rng or not os.path.isfile(path):
            return super().do_GET()
        time.sleep(float(os.environ.get("LATENCY", "0")))   # simulate a slow network
        size = os.path.getsize(path)
        start, _, end = rng.replace("bytes=", "").partition("-")
        start = int(start)
        end = min(int(end) if end else size - 1, size - 1)
        with open(path, "rb") as f:
            f.seek(start)
            data = f.read(end - start + 1)
        SERVED["bytes"] += len(data)
        SERVED["ranges"] += 1
        self.send_response(206)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()
        self.wfile.write(data)


def to_page(page, x, y):
    """OS screen pixel -> page coordinate."""
    r = page.evaluate("(() => { const c = document.querySelector('#screen canvas');"
                      " const b = c.getBoundingClientRect(); return [b.left, b.top, b.width, b.height, c.width, c.height]; })()")
    return r[0] + (x + 0.5) * r[2] / r[4], r[1] + (y + 0.5) * r[3] / r[5]


def boot(page, url, errors):
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.on("console", lambda m: m.type == "error" and errors.append(m.text))
    page.goto(url)
    page.wait_for_function("document.querySelector('#status').classList.contains('on')", timeout=90000)
    time.sleep(1.5)


def touch_drag(cdp, page, path):
    pts = [to_page(page, x, y) for x, y in path]
    cdp.send("Input.dispatchTouchEvent", {"type": "touchStart", "touchPoints": [{"x": pts[0][0], "y": pts[0][1]}]})
    time.sleep(0.15)
    for px, py in pts[1:]:
        cdp.send("Input.dispatchTouchEvent", {"type": "touchMove", "touchPoints": [{"x": px, "y": py}]})
        time.sleep(0.08)
    cdp.send("Input.dispatchTouchEvent", {"type": "touchEnd", "touchPoints": []})
    time.sleep(0.3)


def tap(page, x, y):
    page.touchscreen.tap(*to_page(page, x, y))


def main():
    os.makedirs(OUT, exist_ok=True)
    httpd = socketserver.TCPServer(("127.0.0.1", 0), partial(Quiet, directory=ROOT))
    url = f"http://127.0.0.1:{httpd.server_address[1]}/index.html"
    threading.Thread(target=httpd.serve_forever, daemon=True).start()

    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path="/usr/bin/google-chrome", args=["--no-sandbox"])

        # ---- phone with a touchscreen ----
        errors = []
        ctx = browser.new_context(viewport={"width": 390, "height": 844}, device_scale_factor=2,
                                  has_touch=True, is_mobile=True)
        page = ctx.new_page()
        boot(page, url, errors)
        cdp = ctx.new_cdp_session(page)
        print(f"after boot: {SERVED['ranges']} disk range requests, {SERVED['bytes'] // 1024} KB of the disk")

        tap(page, 43, 100); time.sleep(0.08); tap(page, 43, 100)      # double-tap Files
        time.sleep(1.5)
        tap(page, 200, 197); time.sleep(0.08); tap(page, 200, 197)    # double-tap the Welcome file
        time.sleep(1.5)
        page.fill("#line", "Typed on a phone!")                        # into Notepad
        page.click("button[type=submit]")
        time.sleep(1.0)
        tap(page, 220, 114)                                            # Notepad's Save button
        time.sleep(1.5)
        page.screenshot(path=f"{OUT}/phone_notepad.png", full_page=True)
        tap(page, 43, 244); time.sleep(0.08); tap(page, 43, 244)      # Sketch
        time.sleep(1.0)
        touch_drag(cdp, page, [(260, 260), (300, 240), (350, 280), (400, 250)])
        page.screenshot(path=f"{OUT}/phone_sketch.png", clip={"x": 0, "y": 0, "width": 390, "height": 420})
        print(f"total: {SERVED['ranges']} disk range requests, {SERVED['bytes'] // 1024} KB of the disk")
        print("phone errors:", errors or "none")
        ctx.close()
        browser.close()
    httpd.shutdown()


if __name__ == "__main__":
    main()
