"""Application discovery and launching shared by reich-launch and reich-start.

Parses .desktop files (no GLib dependency), deduplicates by name, and launches
commands with the terminal handling both UIs expect. Keep this module
dependency-free so the launcher, Start menu and tests can import it.
"""

import glob
import os
import shlex
import subprocess

APPLICATION_DIRS = (
    "/usr/share/applications",
    os.path.expanduser("~/.local/share/applications"),
)

DEFAULT_ICON = "application-x-executable"


def _parse(path):
    name = exec_line = icon = comment = None
    terminal = no_display = hidden = False
    in_entry = False
    try:
        with open(path, encoding="utf-8", errors="replace") as handle:
            for line in handle:
                line = line.strip()
                if line.startswith("["):
                    in_entry = line == "[Desktop Entry]"
                    continue
                if not in_entry or "=" not in line:
                    continue
                key, value = line.split("=", 1)
                if key == "Name" and not name:
                    name = value
                elif key == "Exec" and not exec_line:
                    exec_line = value
                elif key == "Icon" and not icon:
                    icon = value
                elif key == "Comment" and not comment:
                    comment = value
                elif key == "NoDisplay":
                    no_display = value.lower() == "true"
                elif key == "Hidden":
                    hidden = value.lower() == "true"
                elif key == "Terminal":
                    terminal = value.lower() == "true"
    except OSError:
        return None
    if not name or not exec_line or no_display or hidden:
        return None
    return {
        "name": name,
        "exec": exec_line,
        "icon": icon or DEFAULT_ICON,
        "comment": comment or "",
        "terminal": terminal,
        "path": path,
    }


def scan():
    """Return desktop entries sorted by name, deduplicated by display name."""
    entries = []
    seen = set()
    for directory in APPLICATION_DIRS:
        for path in sorted(glob.glob(os.path.join(directory, "*.desktop"))):
            entry = _parse(path)
            if entry is None or entry["name"] in seen:
                continue
            seen.add(entry["name"])
            entries.append(entry)
    entries.sort(key=lambda item: item["name"].lower())
    return entries


def clean_exec(cmd):
    """Strip field codes and split a Desktop Entry Exec line."""
    for token in ("%u", "%U", "%f", "%F", "%i", "%c", "%k"):
        cmd = cmd.replace(token, "")
    try:
        return shlex.split(cmd)
    except ValueError:
        return []


def launch_env():
    """Environment for launched apps.

    The panel/desktop are started with LD_PRELOAD=libgtk4-layer-shell.so (needed
    in-process for layer-shell). Leaking that preload into GTK3 clients (Firefox)
    crashes them with "gdk_display_manager_get() was called before gtk_init()".
    """
    env = os.environ.copy()
    env.pop("LD_PRELOAD", None)
    return env


def launch(entry):
    """Launch a scanned entry; returns False when the command is invalid."""
    argv = clean_exec(entry.get("exec", ""))
    if not argv:
        return False
    if entry.get("terminal"):
        argv = ["foot", "-e"] + argv
    try:
        subprocess.Popen(argv, start_new_session=True, env=launch_env())
        return True
    except OSError:
        return False
