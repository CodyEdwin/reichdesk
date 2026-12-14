"""Shared desktop appearance settings for ReichArch UI scripts.

The same key=value file is read by the C compositor (decor.c titles) and the
Python panel/background/launcher, so a single settings app controls them all.
Keep this module dependency-free (stdlib only).
"""
import os
import tempfile

DEFAULTS = {
    "font_family": "JetBrainsMono Nerd Font",
    "font_size": 12,
    "panel_height": 30,
    "panel_position": "top",
    "icon_size": 44,
    "panel_bg": "#101720",
    "panel_fg": "#d7dde5",
    "panel_accent": "#1793d1",
    "wall_top": "#0b1620",
    "wall_bottom": "#1b2730",
}


def path():
    home = os.environ.get("HOME") or "/home/reich"
    return os.path.join(home, ".config", "reichdesk", "ui.conf")


def _clean_color(value, fallback):
    value = (value or "").strip()
    if len(value) == 7 and value.startswith("#"):
        try:
            int(value[1:], 16)
            return value
        except ValueError:
            pass
    return fallback


def _clean_family(value):
    value = (value or "").strip().replace('"', "")
    return value or DEFAULTS["font_family"]


def load():
    cfg = dict(DEFAULTS)
    try:
        with open(path(), encoding="utf-8") as handle:
            for line in handle:
                line = line.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                key, value = line.split("=", 1)
                key = key.strip()
                value = value.strip()
                if key == "font_family":
                    cfg[key] = _clean_family(value)
                elif key == "font_size":
                    try:
                        size = int(float(value))
                        if 6 <= size <= 36:
                            cfg[key] = size
                    except ValueError:
                        pass
                elif key == "panel_height":
                    try:
                        height = int(float(value))
                        if 20 <= height <= 60:
                            cfg[key] = height
                    except ValueError:
                        pass
                elif key == "icon_size":
                    try:
                        size = int(float(value))
                        if 28 <= size <= 56:
                            cfg[key] = size
                    except ValueError:
                        pass
                elif key == "panel_position":
                    if value in ("top", "bottom"):
                        cfg[key] = value
                elif key in ("panel_bg", "panel_fg", "panel_accent",
                             "wall_top", "wall_bottom"):
                    cfg[key] = _clean_color(value, DEFAULTS[key])
    except OSError:
        pass
    return cfg


def save(cfg):
    target = path()
    os.makedirs(os.path.dirname(target), exist_ok=True)
    lines = [
        "# ReichArch desktop appearance (edited by reich-settings)",
        "font_family=%s" % _clean_family(cfg.get("font_family")),
        "font_size=%d" % int(cfg.get("font_size", 12)),
        "panel_height=%d" % int(cfg.get("panel_height", 30)),
        "panel_position=%s" % cfg.get("panel_position", "top"),
        "icon_size=%d" % int(cfg.get("icon_size", 44)),
        "panel_bg=%s" % _clean_color(cfg.get("panel_bg"), DEFAULTS["panel_bg"]),
        "panel_fg=%s" % _clean_color(cfg.get("panel_fg"), DEFAULTS["panel_fg"]),
        "panel_accent=%s" % _clean_color(cfg.get("panel_accent"),
                                         DEFAULTS["panel_accent"]),
        "wall_top=%s" % _clean_color(cfg.get("wall_top"), DEFAULTS["wall_top"]),
        "wall_bottom=%s" % _clean_color(cfg.get("wall_bottom"),
                                        DEFAULTS["wall_bottom"]),
        "",
    ]
    directory = os.path.dirname(target)
    fd, temp = tempfile.mkstemp(dir=directory, prefix=".ui-", text=True)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write("\n".join(lines))
        os.replace(temp, target)
    finally:
        if os.path.exists(temp):
            os.unlink(temp)


def font_css(cfg):
    return '"%s", monospace' % _clean_family(cfg.get("font_family"))


def panel_css(cfg):
    """CSS shared by the panel and launcher."""
    return """
window { background-color: %(bg)s; }
label {
    color: %(fg)s; font-family: %(font)s; font-size: %(size)dpx;
}
button {
    background: transparent; border: none; border-radius: 4px;
    padding: 0 8px; color: %(dim)s; font-family: %(font)s;
    font-size: %(size)dpx;
}
button:hover { background-color: %(hover)s; color: %(fg)s; }
button.focused { background-color: %(accent)s; color: #04121c; font-weight: bold; }
button.apps { color: %(fg)s; border: 1px solid %(line)s; }
button.task {
    background: transparent; border: none; border-radius: 4px;
    padding: 0 8px; color: %(task)s; font-family: %(font)s;
    font-size: %(size)dpx;
}
button.task:hover { background-color: %(hover)s; color: %(fg)s; }
button.task.focused { background-color: %(accent)s; color: #04121c; }
button.task.min { color: %(dim)s; font-style: italic; }
button.tray { background: transparent; border: none; padding: 0 4px; }
button.tray:hover { background-color: %(hover)s; border-radius: 4px; }
button.wscell {
    min-width: 14px; min-height: 9px; padding: 0; margin: 0;
    border-radius: 2px; border: 1px solid %(line)s;
    background-color: #1b2735;
}
button.wscell:hover { background-color: %(hover)s; }
button.wscell.focused {
    background-color: %(accent)s; border-color: %(accent)s;
}
.session-menu, .tray-menu, .panel-menu {
    background-color: %(bg)s; border: 1px solid %(line)s;
    border-radius: 8px; padding: 6px;
}
.session-menu button, .tray-menu button, .panel-menu button, \
.session-menu checkbutton { padding: 6px 10px; }
.calendar-card {
    background-color: %(bg)s; border: 1px solid %(line)s;
    border-radius: 8px; padding: 8px;
}
.calendar-card calendar { background: transparent; color: %(fg)s; }
.calendar-card calendar:selected,
.calendar-card calendar:indeterminate {
    background-color: %(accent)s; color: #04121c;
}
.calendar-card calendar button { padding: 1px 5px; }
label.tray-menu-title {
    color: %(dim)s; font-size: %(small)dpx; padding: 2px 6px;
}
.tray-menu separator {
    background-color: %(line)s; min-height: 1px; margin: 3px 2px;
}
label.clock { color: %(fg)s; }
button.clock {
    background: transparent; border: none; border-radius: 4px;
    padding: 0 6px; color: %(fg)s;
    font-family: %(font)s; font-size: %(size)dpx;
}
button.clock:hover { background-color: %(hover)s; color: %(fg)s; }
label.batt { color: #43c07a; }
.notify-layer { background: transparent; }
.notify-card {
    background-color: rgba(16, 23, 32, 0.96);
    border: 1px solid #223040; border-radius: 10px;
    padding: 10px 12px; min-width: 320px;
}
.notify-title { color: %(fg)s; font-weight: bold; }
.notify-body { color: #aeb9c6; }
.notify-history {
    background-color: %(bg)s; border: 1px solid #223040;
    border-radius: 8px; padding: 8px;
}
.notify-history-row { border-bottom: 1px solid #223040; padding: 6px 2px; }
.notify-history-app { color: %(accent)s; font-size: %(small)dpx; }
.notify-history-time { color: %(dim)s; font-size: %(small)dpx; }
.notify-history-summary { color: %(fg)s; font-weight: bold; }
.notify-history-body { color: #aeb9c6; }
""" % {
        "bg": cfg["panel_bg"],
        "fg": cfg["panel_fg"],
        "font": font_css(cfg),
        "size": int(cfg["font_size"]),
        "small": max(9, int(cfg["font_size"]) - 2),
        "dim": "#7b8794",
        "task": "#aeb9c6",
        "hover": "#1b2735",
        "accent": cfg["panel_accent"],
        "line": "#223040",
    }
