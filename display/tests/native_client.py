#!/usr/bin/env python3
"""Tiny reference client for the reich-display wire protocol.

Used by the bridge's tests and handy for manual verification:

    ./native_client.py shot /tmp/desk.png
    ./native_client.py click 640 400
    ./native_client.py char x
    ./native_client.py key 28 down      # evdev Enter
    ./native_client.py mods 1           # XKB Shift mask

The protocol is documented in ../display.h.  Standard library only.
"""

import socket
import struct
import sys
import time
import zlib

HOST = "127.0.0.1"
PORT = 5901
HELLO_MAGIC = 0x52434844  # "RCHD"
FRAME_MAGIC = 0x52434846  # "RCHF"
BTN_LEFT = 0x110
BTN_RIGHT = 0x111
BTN_MIDDLE = 0x112


class Bridge:
    def __init__(self, host=HOST, port=PORT, timeout=10.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.width, self.height, self.stride = 0, 0, 0
        self._hello()

    def _read(self, n):
        data = b""
        while len(data) < n:
            chunk = self.sock.recv(n - len(data))
            if not chunk:
                raise EOFError("bridge closed the connection")
            data += chunk
        return data

    def _hello(self):
        magic, version, width, height, stride = struct.unpack(
            "!5I", self._read(20))
        if magic != HELLO_MAGIC:
            raise ValueError("bad greeting magic 0x%08x" % magic)
        if version != 1:
            raise ValueError("unsupported protocol version %d" % version)
        self.width, self.height, self.stride = width, height, stride

    def frame(self):
        magic, _seq, width, height = struct.unpack("!4I", self._read(16))
        if magic != FRAME_MAGIC:
            raise ValueError("bad frame magic 0x%08x" % magic)
        if (width, height) != (self.width, self.height):
            raise ValueError("frame size changed")
        return self._read(width * 4 * height)

    def send(self, kind, a=0, b=0, c=0, d=0):
        self.sock.sendall(struct.pack("!5I", kind, a & 0xFFFFFFFF,
                                      b & 0xFFFFFFFF, c & 0xFFFFFFFF,
                                      d & 0xFFFFFFFF))

    def motion(self, x, y):
        self.send(1, x, y)

    def button(self, code, pressed):
        self.send(2, code, 1 if pressed else 0)

    def click(self, x, y, code=BTN_LEFT):
        self.motion(x, y)
        time.sleep(0.05)
        self.button(code, True)
        time.sleep(0.05)
        self.button(code, False)

    def axis(self, horizontal, pixels, discrete=0):
        self.send(3, 1 if horizontal else 0, pixels, discrete)

    def modifiers(self, mask):
        self.send(6, mask)

    def output(self, width, height):
        self.send(7, width, height)

    def cursor_overlay(self, on):
        self.send(8, 1 if on else 0)

    def key(self, code, pressed, mods=None):
        if mods is not None:
            self.modifiers(mods)
        self.send(4, code, 1 if pressed else 0)

    def char(self, text):
        for ch in text:
            self.send(5, ord(ch))

    def close(self):
        self.sock.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def write_png(path, width, height, bgra):
    """Encode a BGRA frame as PNG (no third-party modules)."""
    stride = width * 4
    raw = bytearray()
    for y in range(height):
        raw.append(0)  # filter: none
        row = bgra[y * stride:(y + 1) * stride]
        rgb = bytearray(width * 3)
        rgb[0::3] = row[2::4]
        rgb[1::3] = row[1::4]
        rgb[2::3] = row[0::4]
        raw += rgb

    def chunk(tag, data):
        return (struct.pack("!I", len(data)) + tag + data +
                struct.pack("!I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    png = (b"\x89PNG\r\n\x1a\n" +
           chunk(b"IHDR", struct.pack("!IIBBBBB", width, height,
                                      8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(bytes(raw), 6)) +
           chunk(b"IEND", b""))
    with open(path, "wb") as fh:
        fh.write(png)


USAGE = """usage:
  native_client.py shot OUT.png
  native_client.py click X Y [left|right|middle]
  native_client.py motion X Y
  native_client.py char TEXT
  native_client.py key CODE down|up
  native_client.py mods MASK
  native_client.py output WIDTH HEIGHT
  native_client.py scroll X Y PIXELS
  native_client.py wheel X Y NOTCHES
"""


def main(argv):
    if len(argv) < 2:
        sys.stderr.write(USAGE)
        return 2
    cmd = argv[1]
    with Bridge() as bridge:
        if cmd == "shot" and len(argv) == 3:
            write_png(argv[2], bridge.width, bridge.height, bridge.frame())
        elif cmd == "click" and len(argv) >= 4:
            code = BTN_LEFT
            if len(argv) >= 5:
                code = {"left": BTN_LEFT, "right": BTN_RIGHT,
                        "middle": BTN_MIDDLE}[argv[4]]
            bridge.click(int(argv[2]), int(argv[3]), code)
        elif cmd == "motion" and len(argv) == 4:
            bridge.motion(int(argv[2]), int(argv[3]))
        elif cmd == "char" and len(argv) == 3:
            bridge.char(argv[2])
        elif cmd == "key" and len(argv) == 4:
            bridge.key(int(argv[2]), argv[3] == "down")
        elif cmd == "mods" and len(argv) == 3:
            bridge.modifiers(int(argv[2]))
        elif cmd == "output" and len(argv) == 4:
            bridge.output(int(argv[2]), int(argv[3]))
        elif cmd == "scroll" and len(argv) == 5:
            bridge.motion(int(argv[2]), int(argv[3]))
            bridge.axis(False, int(argv[4]))
        elif cmd == "wheel" and len(argv) == 5:
            bridge.motion(int(argv[2]), int(argv[3]))
            n = int(argv[4])
            bridge.axis(False, n * 48, n)
        else:
            sys.stderr.write(USAGE)
            return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
