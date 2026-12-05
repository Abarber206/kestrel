#!/usr/bin/env python3
"""Turn a text file into a C header holding it as a string: embed.py NAME input output"""
import sys

name, src, out = sys.argv[1:4]
data = open(src, "rb").read()
lines = []
for line in data.split(b"\n"):
    esc = line.replace(b"\\", b"\\\\").replace(b'"', b'\\"').replace(b"\t", b"\\t")
    lines.append('    "' + esc.decode("utf-8").replace("??", "?\\?") + '\\n"')
with open(out, "w") as f:
    f.write(f"/* made from {src} by tools/embed.py */\nstatic const char {name}[] =\n")
    f.write("\n".join(lines) + ";\n")
