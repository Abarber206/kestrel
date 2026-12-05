#!/usr/bin/env python3
"""Serve build/web locally and drive it with headless Chrome (phone-sized)."""
import http.server
import socketserver
import sys
import threading
import time
from functools import partial

from playwright.sync_api import sync_playwright

ROOT = sys.argv[1] if len(sys.argv) > 1 else "build/web"
OUT = sys.argv[2] if len(sys.argv) > 2 else "/tmp/web"


class Quiet(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm"}

    def log_message(self, *a):
        pass


def main():
    import os
    os.makedirs(OUT, exist_ok=True)
    httpd = socketserver.TCPServer(("127.0.0.1", 0), partial(Quiet, directory=ROOT))
    port = httpd.server_address[1]
    threading.Thread(target=httpd.serve_forever, daemon=True).start()

    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path="/usr/bin/google-chrome", args=["--no-sandbox"])
        page = browser.new_page(viewport={"width": 390, "height": 844}, device_scale_factor=2)
        errors = []
        page.on("pageerror", lambda e: errors.append(str(e)))
        page.on("console", lambda m: m.type == "error" and errors.append(m.text))
        page.goto(f"http://127.0.0.1:{port}/index.html")

        t0 = time.time()
        page.wait_for_function("document.querySelector('#status').classList.contains('on')", timeout=90000)
        print(f"booted in browser after {time.time() - t0:.1f}s")
        time.sleep(1.5)

        # use the phone command box
        page.fill("#line", "mem")
        page.click("button[type=submit]")
        time.sleep(1.5)
        page.fill("#line", "colr")
        page.press("#line", "Enter")
        time.sleep(1.0)
        page.click("[data-k=up]")       # recall 'colr'
        time.sleep(0.4)
        page.click("[data-k=bksp]")     # -> 'col'
        time.sleep(0.4)
        page.fill("#line", "or green")  # typed text gets appended -> 'color green'
        page.press("#line", "Enter")
        time.sleep(1.5)
        page.screenshot(path=f"{OUT}/phone.png", full_page=True)

        # desktop size, typing straight into the emulator
        page.set_viewport_size({"width": 1100, "height": 900})
        page.click("#screen")
        page.keyboard.type("date\n", delay=60)
        time.sleep(1.5)
        page.screenshot(path=f"{OUT}/desktop.png")
        print("errors:", errors or "none")
        browser.close()
    httpd.shutdown()


if __name__ == "__main__":
    main()
