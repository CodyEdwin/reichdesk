"""Thin client for the C Start menu daemon (`reich-start`).

The menu itself is a small GTK4 C program (startmenu/reich-start.c) that runs
resident for the session and serves the `reich-start.sock` Unix socket. The
Python panel just sends `toggle` so it never builds or scans a single widget.
"""

import os
import socket
import subprocess
import time

SOCKET_NAME = "reich-start.sock"


class StartMenu:
    """Panel-side handle for the C Start menu."""

    def __init__(self, host=None, app=None, on_hide=None):
        self.host = host
        self.app = app
        self.on_hide = on_hide

    def _socket_path(self):
        runtime = os.environ.get("XDG_RUNTIME_DIR") or os.path.expanduser(
            "~/.run")
        return os.path.join(runtime, SOCKET_NAME)

    def _spawn(self):
        env = os.environ.copy()
        # The daemon links gtk4-layer-shell itself; never pass the panel's
        # preload (it unsets it for its own children too).
        env.pop("LD_PRELOAD", None)
        env.setdefault("GDK_BACKEND", "wayland")
        try:
            subprocess.Popen(["reich-start"], env=env,
                             start_new_session=True,
                             stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        except OSError:
            return False
        return True

    def _send(self, command):
        path = self._socket_path()
        for attempt in (0, 1):
            try:
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                sock.settimeout(0.4)
                sock.connect(path)
                sock.sendall((command + "\n").encode())
                sock.close()
                return True
            except OSError:
                try:
                    sock.close()
                except OSError:
                    pass
                if attempt == 0:
                    self._spawn()
                    time.sleep(0.15)
        return False

    def toggle(self):
        self._send("toggle")

    def show(self):
        self._send("show")

    def hide(self):
        self._send("hide")
