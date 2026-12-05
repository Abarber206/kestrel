#!/usr/bin/env python3
"""Test helper: lets QEMU reach real https sites from a sandbox that only
allows outbound connections through an HTTP CONNECT proxy.

Listens on port 443. For each connection it reads the TLS ClientHello,
finds the server name (SNI), opens a CONNECT tunnel to that host through
$HTTPS_PROXY and then just copies bytes both ways. TLS stays end to end:
Kestrel sees the real site's real certificates. Put the names in the
guest's /System/hosts pointing at 10.0.2.2 (QEMU's address for this host).
"""
import asyncio
import os
import sys
from urllib.parse import urlparse

PROXY = urlparse(os.environ.get("HTTPS_PROXY", "http://127.0.0.1:3128"))


def sni(hello):
    try:
        p = 5 + 4 + 2 + 32
        p += 1 + hello[p]
        p += 2 + int.from_bytes(hello[p:p + 2], "big")
        p += 1 + hello[p]
        end = p + 2 + int.from_bytes(hello[p:p + 2], "big")
        p += 2
        while p + 4 <= end:
            t, n = int.from_bytes(hello[p:p + 2], "big"), int.from_bytes(hello[p + 2:p + 4], "big")
            if t == 0:
                ln = int.from_bytes(hello[p + 7:p + 9], "big")
                return hello[p + 9:p + 9 + ln].decode()
            p += 4 + n
    except (IndexError, UnicodeDecodeError):
        pass
    return None


async def pipe(r, w):
    try:
        while data := await r.read(65536):
            w.write(data)
            await w.drain()
    except (ConnectionError, asyncio.IncompleteReadError):
        pass
    finally:
        w.close()


async def handle(cr, cw):
    first = await cr.read(4096)
    host = sni(first)
    if not host:
        cw.close()
        return
    pr, pw = await asyncio.open_connection(PROXY.hostname, PROXY.port)
    pw.write(f"CONNECT {host}:443 HTTP/1.1\r\nHost: {host}:443\r\n\r\n".encode())
    await pw.drain()
    resp = await pr.readuntil(b"\r\n\r\n")
    status = resp.split(b"\r\n")[0].decode()
    print(f"relay: {host}: {status}", flush=True)
    if b" 200" not in resp.split(b"\r\n")[0]:
        cw.close()
        return
    pw.write(first)
    await asyncio.gather(pipe(cr, pw), pipe(pr, cw))


async def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 443
    srv = await asyncio.start_server(handle, "0.0.0.0", port)
    async with srv:
        await srv.serve_forever()

asyncio.run(main())
