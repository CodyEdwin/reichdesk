#!/usr/bin/env python3
"""Guard against GTK widgets that create popup windows on layer surfaces.

GTK4 tooltips and GtkPopover on a wlr-layer-shell window create an xdg_popup
whose parent is not an xdg_toplevel.  The compositor cannot place such a popup
and GTK blocks its main loop waiting for the popup configure, which freezes
the panel/start menu/desktop.  Layer-shell clients use layer cards instead.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, ".."))
FILES = [
    "bin/reich-shell",
    "bin/reich-desktop",
    "bin/reich-launch",
    "bin/reich-bg",
    "lib/reich_tray.py",
    "startmenu/reich-start.c",
]
FORBIDDEN = [
    "set_tooltip_text(",
    "set_has_tooltip(",
    "gtk_widget_set_tooltip",
    "gtk_popover_",
    "Gtk.Popover(",
    "Gtk.MenuButton(",
    "gtk_menu_button_",
]


def strip_comments(text, path):
    if path.endswith(".c"):
        out = []
        i = 0
        in_block = False
        in_line = False
        while i < len(text):
            pair = text[i:i + 2]
            if in_line:
                if text[i] == "\n":
                    in_line = False
                    out.append("\n")
                i += 1
            elif in_block:
                if pair == "*/":
                    in_block = False
                    i += 2
                else:
                    i += 1
            elif pair == "/*":
                in_block = True
                i += 2
            elif pair == "//":
                in_line = True
                i += 2
            else:
                out.append(text[i])
                i += 1
        return "".join(out)
    lines = []
    for line in text.splitlines():
        stripped = line.lstrip()
        if stripped.startswith("#"):
            continue
        lines.append(line)
    return "\n".join(lines)


def main():
    failures = []
    for rel in FILES:
        path = os.path.join(ROOT, rel)
        with open(path, "r", encoding="utf-8") as fh:
            code = strip_comments(fh.read(), path)
        for i, line in enumerate(code.splitlines(), 1):
            for needle in FORBIDDEN:
                if needle in line:
                    failures.append("%s:%d: %s" % (rel, i, needle))
    if failures:
        sys.stderr.write("layer-shell popup/tooltip hazard:\n" +
                         "\n".join(failures) + "\n")
        return 1
    print("layer-shell safety tests: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
