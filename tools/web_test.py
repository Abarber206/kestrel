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


class Quiet(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm"}

    def log_message(self, *a):
        pass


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

        tap(page, 43, 110); time.sleep(0.08); tap(page, 43, 110)      # double-tap Sketch
        time.sleep(1.0)
        touch_drag(cdp, page, [(200, 250), (240, 230), (290, 270), (340, 300), (390, 260), (430, 300)])
        touch_drag(cdp, page, [(300, 57), (320, 120), (340, 180)])     # drag Sketch by its title bar
        page.screenshot(path=f"{OUT}/phone_sketch.png", full_page=True)
        tap(page, 40, 585)                                            # Kestrel menu
        time.sleep(0.6)
        page.screenshot(path=f"{OUT}/phone_menu.png", clip={"x": 0, "y": 0, "width": 390, "height": 420})
        tap(page, 60, 498)                                            # About Kestrel
        time.sleep(0.8)
        page.screenshot(path=f"{OUT}/phone_about.png", clip={"x": 0, "y": 0, "width": 390, "height": 420})
        print("phone errors:", errors or "none")
        ctx.close()

        # ---- desktop with a mouse ----
        errors = []
        ctx = browser.new_context(viewport={"width": 1100, "height": 900})
        page = ctx.new_page()
        boot(page, url, errors)
        page.mouse.dblclick(*to_page(page, 43, 34))                    # open a second terminal
        time.sleep(1.0)
        page.keyboard.type("windows\n", delay=50)
        time.sleep(1.0)
        x0, y0 = to_page(page, 260, 57)                                # drag the new terminal
        page.mouse.move(x0, y0)
        page.mouse.down()
        for i in range(1, 11):
            page.mouse.move(x0 + i * 6, y0 + i * 9)
            time.sleep(0.03)
        page.mouse.up()
        time.sleep(0.6)
        page.screenshot(path=f"{OUT}/desktop.png")
        print("desktop errors:", errors or "none")
        browser.close()
    httpd.shutdown()


if __name__ == "__main__":
    main()
