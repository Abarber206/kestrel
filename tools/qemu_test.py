#!/usr/bin/env python3
"""Boot Kestrel in headless QEMU and drive it from a little script.

usage: qemu_test.py IMAGE OUTDIR step [step ...]
steps:  wait:SECONDS   shot:NAME   type:TEXT (use \\n for Enter)   key:NAME
        abs:X,Y (absolute pointer, screen pixels)   down / up / click / dclick (left button)
        rel:DX,DY (PS/2 relative move)   pdown / pup / pclick (PS/2 button)
env:    QEMU_DISK (ide|ahci|usb), QEMU_MEM (MB), QEMU_MACHINE (e.g. pc,vmport=off), SCREEN (WxH for abs scaling)
"""
import json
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
        self.s.settimeout(0.05)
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


class QMP:
    def __init__(self, path):
        for _ in range(50):
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.1)
        self.f = self.s.makefile("rw")
        self.f.readline()
        self.cmd("qmp_capabilities")

    def cmd(self, name, **args):
        msg = {"execute": name}
        if args:
            msg["arguments"] = args
        self.f.write(json.dumps(msg) + "\n")
        self.f.flush()
        while True:
            reply = json.loads(self.f.readline())
            if "return" in reply or "error" in reply:
                if "error" in reply:
                    print("QMP error:", reply["error"])
                return reply

    def events(self, *evs):
        self.cmd("input-send-event", events=list(evs))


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
    qsock = "/tmp/kestrel-qmp.sock"
    if os.path.exists(qsock):
        os.unlink(qsock)
    machine = os.environ.get("QEMU_MACHINE")
    sw, sh = (int(v) for v in os.environ.get("SCREEN", "800x600").split("x"))
    disk = os.environ.get("QEMU_DISK", "ide")
    if disk == "ahci":
        drive = ["-device", "ahci,id=ahci", "-drive", f"id=d0,file={image},format=raw,if=none",
                 "-device", "ide-hd,drive=d0,bus=ahci.0"]
    elif disk == "usb":
        drive = ["-device", "qemu-xhci", "-drive", f"id=d0,file={image},format=raw,if=none",
                 "-device", "usb-storage,drive=d0,bootindex=0"]
    else:
        drive = ["-drive", f"file={image},format=raw"]
    qemu = subprocess.Popen([
        "qemu-system-i386", *drive, "-m", os.environ.get("QEMU_MEM", "128"),
        "-serial", f"file:{serial}", "-display", "none", "-no-reboot",
        "-monitor", f"unix:{sock},server,nowait", "-qmp", f"unix:{qsock},server,nowait",
    ] + (["-machine", machine] if machine else []) + os.environ.get("QEMU_EXTRA", "").split())
    try:
        mon = Monitor(sock)
        qmp = QMP(qsock)
        btn = lambda down: {"type": "btn", "data": {"down": down, "button": "left"}}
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
            elif kind == "abs":
                x, y = (int(v) for v in arg.split(","))
                qmp.events({"type": "abs", "data": {"axis": "x", "value": x * 0x7FFF // sw}},
                           {"type": "abs", "data": {"axis": "y", "value": y * 0x7FFF // sh}})
                time.sleep(0.15)
            elif kind in ("down", "up"):
                qmp.events(btn(kind == "down"))
                time.sleep(0.15)
            elif kind == "click":
                qmp.events(btn(True)); time.sleep(0.12); qmp.events(btn(False)); time.sleep(0.12)
            elif kind == "dclick":
                for _ in range(2):
                    qmp.events(btn(True)); time.sleep(0.06); qmp.events(btn(False)); time.sleep(0.06)
                time.sleep(0.2)
            elif kind == "relrep":
                dx, dy, n = (int(v) for v in arg.split(","))
                for _ in range(n):
                    mon.cmd(f"mouse_move {dx} {dy}")
                time.sleep(0.2)
            elif kind == "rel":
                dx, dy = (int(v) for v in arg.split(","))
                mon.cmd(f"mouse_move {dx} {dy}")
                time.sleep(0.1)
            elif kind in ("pdown", "pup"):
                mon.cmd(f"mouse_button {1 if kind == 'pdown' else 0}")
                time.sleep(0.1)
            elif kind == "pclick":
                mon.cmd("mouse_button 1"); time.sleep(0.1); mon.cmd("mouse_button 0"); time.sleep(0.1)
        print("qemu still running:", qemu.poll() is None)
    finally:
        qemu.kill()
        qemu.wait()
    print(open(serial).read())


if __name__ == "__main__":
    main()
