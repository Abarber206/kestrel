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


def cmd(page, text, wait=1.0):
    page.fill("#line", text)
    page.click("button[type=submit]")
    time.sleep(wait)


def shot(page, name):
    page.screenshot(path=f"{OUT}/{name}.png", clip={"x": 0, "y": 0, "width": 390, "height": 420})


def main():
    os.makedirs(OUT, exist_ok=True)
    httpd = socketserver.TCPServer(("127.0.0.1", 0), partial(Quiet, directory=ROOT))
    port = httpd.server_address[1]
    # "localhost" so that v86's fetch network can reach this server as http://PORT.external/
    # (it only forwards port 80, and maps PORT.external to localhost:PORT)
    url = f"http://localhost:{port}/index.html"
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    scenario = os.environ.get("SCENARIO", "net")

    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path="/usr/bin/google-chrome", args=["--no-sandbox", "--autoplay-policy=no-user-gesture-required"])
        errors = []
        ctx = browser.new_context(viewport={"width": 390, "height": 844}, device_scale_factor=2,
                                  has_touch=True, is_mobile=True)
        page = ctx.new_page()
        page.on("console", lambda m: m.type in ("warning", "error") and print("console:", m.text[:200]))
        boot(page, url, errors)
        if scenario == "net":
            time.sleep(3)
            cmd(page, "net", 1.5)
            cmd(page, "host example.com", 2.5)
            cmd(page, "ping 192.168.86.1 2", 3.5)
            shot(page, "phone_net")
            cmd(page, f"wget http://{port}.external/web/files/notes.txt", 4)
            cmd(page, "cat notes.txt", 1.5)
            shot(page, "phone_wget")
            cmd(page, f"web http://{port}.external/web/", 5)
            shot(page, "phone_web")
            # Kestrel Web has the keyboard now: typing goes to its address bar
            cmd(page, f"{port}.external/web/files/Fanfare.wav", 6)   # not a page: saved to Downloads
            shot(page, "phone_download")
        elif scenario == "apps":
            for x, y in [(43, 318), (43, 318)]:
                pass
            page.touchscreen.tap(*to_page(page, 43, 318)); time.sleep(0.12); page.touchscreen.tap(*to_page(page, 43, 318))
            time.sleep(3)
            shot(page, "phone_solitaire")
            cmd(page, "settings", 2)
            shot(page, "phone_settings")
            cmd(page, "media /Music/Chimes.wav", 2)
            shot(page, "phone_media")
            print("audio:", page.evaluate("window.kestrel.speaker_adapter && window.kestrel.speaker_adapter.audio_context.state"))
        elif scenario == "js":
            time.sleep(2)
            cmd(page, "js -e \"print(1/3, 2**64, [1,2,3].map(x => x * x))\"", 3)
            shot(page, "phone_js")
            cmd(page, "mandelbrot", 20)
            shot(page, "phone_mandelbrot")
        print(f"disk: {SERVED['ranges']} range requests, {SERVED['bytes'] // 1024} KB")
        print("errors:", errors or "none")
        ctx.close()
        browser.close()
    httpd.shutdown()


if __name__ == "__main__":
    main()
