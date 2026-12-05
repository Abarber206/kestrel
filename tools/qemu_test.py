#!/usr/bin/env python3
"""Boot Kestrel in headless QEMU and drive it from a little script.

usage: qemu_test.py IMAGE OUTDIR step [step ...]
steps:  wait:SECONDS   shot:NAME   type:TEXT (use \\n for Enter)   key:NAME
"""
import os
import socket
import subprocess
import sys
import time

KEYMAP = {
    " ": "spc", "\n": "ret", "-": "minus", "=": "equal", ".": "dot", ",": "comma",
    "/": "slash", ";": "semicolon", "'": "apostrophe", "[": "bracket_left",
    "]": "bracket_right", "\\": "backslash", "`": "grave_accent", "\b": "backspace",
}
SHIFTED = {"!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7", "*": "8",
           "(": "9", ")": "0", "_": "minus", "+": "equal", ":": "semicolon", '"': "apostrophe",
           "?": "slash", "<": "comma", ">": "dot", "{": "bracket_left", "}": "bracket_right"}


class Monitor:
    def __init__(self, path):
        for _ in range(50):
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.1)
        self.s.settimeout(0.5)
        self.drain()

    def drain(self):
        try:
            while self.s.recv(4096):
                pass
        except OSError:
            pass

    def cmd(self, c):
        self.s.sendall((c + "\n").encode())
        time.sleep(0.05)
        self.drain()


def key_name(ch):
    if ch.isalpha():
        return ("shift-" + ch.lower()) if ch.isupper() else ch
    if ch.isdigit():
        return ch
    if ch in KEYMAP:
        return KEYMAP[ch]
    if ch in SHIFTED:
        return "shift-" + (SHIFTED[ch] if len(SHIFTED[ch]) == 1 else SHIFTED[ch])
    raise ValueError(f"no key for {ch!r}")


def main():
    image, outdir, *steps = sys.argv[1:]
    os.makedirs(outdir, exist_ok=True)
    sock = "/tmp/kestrel-mon.sock"
    if os.path.exists(sock):
        os.unlink(sock)
    serial = os.path.join(outdir, "serial.log")
    qemu = subprocess.Popen([
        "qemu-system-i386", "-drive", f"file={image},format=raw", "-m", os.environ.get("QEMU_MEM", "128"),
        "-serial", f"file:{serial}", "-display", "none", "-no-reboot",
        "-monitor", f"unix:{sock},server,nowait",
    ])
    try:
        mon = Monitor(sock)
        for step in steps:
            kind, _, arg = step.partition(":")
            if kind == "wait":
                time.sleep(float(arg))
            elif kind == "shot":
                ppm = os.path.join(outdir, arg + ".ppm")
                mon.cmd(f"screendump {ppm}")
                time.sleep(0.5)
                subprocess.run(["convert", ppm, os.path.join(outdir, arg + ".png")], check=True)
                os.unlink(ppm)
            elif kind == "type":
                for ch in arg.encode().decode("unicode_escape"):
                    mon.cmd(f"sendkey {key_name(ch)}")
                    time.sleep(0.03)
            elif kind == "key":
                mon.cmd(f"sendkey {arg}")
        print("qemu still running:", qemu.poll() is None)
    finally:
        qemu.kill()
        qemu.wait()
    print(open(serial).read())


if __name__ == "__main__":
    main()
