"""Windows 7-style Start menu widget, hosted by the panel or a standalone app.

The window is created once and hidden/shown, matching the panel's session and
task menus: recreating layer surfaces per click was unreliable, while a single
hidden surface always remaps. `reich_apps` supplies the program list; the panel
owns the orb and calls `toggle()`.
"""

import getpass
import os
import socket
import subprocess

import gi

gi.require_version("Gdk", "4.0")
gi.require_version("Gtk", "4.0")
gi.require_version("Gtk4LayerShell", "1.0")
from gi.repository import Gdk, Gtk, Gtk4LayerShell as LayerShell

import reich_apps
import reich_ui

ORB_PATHS = (
    "/usr/share/pixmaps/reicharch-orb.png",
    "/usr/share/icons/hicolor/128x128/apps/reicharch-orb.png",
)

_css_loaded = False


def _icon(name, size):
    if name and os.path.isabs(name) and os.path.exists(name):
        image = Gtk.Image.new_from_file(name)
    else:
        image = Gtk.Image.new_from_icon_name(name or "application-x-executable")
    image.set_pixel_size(size)
    return image


def _orb(size):
    for path in ORB_PATHS:
        if os.path.exists(path):
            image = Gtk.Image.new_from_file(path)
            image.set_pixel_size(size)
            return image
    image = Gtk.Image.new_from_icon_name("applications-system")
    image.set_pixel_size(size)
    return image


def _install_css(ui):
    global _css_loaded
    if _css_loaded:
        return
    provider = Gtk.CssProvider()
    provider.load_from_data(reich_ui.start_css(ui).encode())
    Gtk.StyleContext.add_provider_for_display(
        Gdk.Display.get_default(), provider,
        Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
    _css_loaded = True


class StartMenu:
    """Start menu surface owned by `host` (a Gtk.Application or a widget)."""

    def __init__(self, host, app=None, on_hide=None):
        self.host = host
        self.app = app or getattr(host, "get_application", lambda: None)()
        self.on_hide = on_hide
        self.ui = reich_ui.load()
        self.all = []
        self.rows = []
        self.win = None
        self.card = None
        self.entry = None
        self.list = None
        self.list_scroll = None
        self.power_pop = None

    # ------------------------------------------------------------------
    # Construction

    def ensure(self):
        if self.win is not None:
            return
        _install_css(self.ui)

        win = Gtk.Window(application=self.app)
        win.set_decorated(False)
        LayerShell.init_for_window(win)
        LayerShell.set_namespace(win, "reich-start")
        LayerShell.set_layer(win, LayerShell.Layer.OVERLAY)
        for edge in (LayerShell.Edge.TOP, LayerShell.Edge.BOTTOM,
                     LayerShell.Edge.LEFT, LayerShell.Edge.RIGHT):
            LayerShell.set_anchor(win, edge, True)
        LayerShell.set_exclusive_zone(win, 0)
        LayerShell.set_keyboard_mode(win, LayerShell.KeyboardMode.NONE)
        display = Gdk.Display.get_default()
        monitors = display.get_monitors() if display is not None else None
        if monitors is not None and monitors.get_n_items() > 0:
            geo = monitors.get_item(0).get_geometry()
            win.set_default_size(geo.width, geo.height)
        else:
            win.set_default_size(1280, 800)

        outer = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        outer.add_css_class("start-scrim")
        outer.set_hexpand(True)
        outer.set_vexpand(True)
        backdrop = Gtk.GestureClick()
        backdrop.connect("pressed", self._on_backdrop)
        outer.add_controller(backdrop)

        card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        card.add_css_class("start-card")
        card.set_size_request(560, -1)
        bottom = self.ui["panel_position"] == "bottom"
        margin = int(self.ui["panel_height"]) + 2
        card.set_halign(Gtk.Align.START)
        card.set_valign(Gtk.Align.BOTTOM if bottom else Gtk.Align.START)
        card.set_margin_start(6)
        if bottom:
            card.set_margin_bottom(margin)
        else:
            card.set_margin_top(margin)
        outer.append(card)
        win.set_child(outer)
        self.card = card

        card.append(self._header())
        card.append(self._body())
        card.append(self._footer())
        self.list_scroll.set_min_content_height(336)
        self.list_scroll.set_max_content_height(336)

        key = Gtk.EventControllerKey()
        key.connect("key-pressed", self._on_key)
        win.add_controller(key)
        self.win = win

    def _header(self):
        head = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        head.add_css_class("start-head")
        head.append(_orb(38))
        names = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        names.set_valign(Gtk.Align.CENTER)
        user = Gtk.Label(label=getpass.getuser(), xalign=0)
        user.add_css_class("start-user")
        host = Gtk.Label(label="ReichArch Linux · %s" % socket.gethostname(),
                         xalign=0)
        host.add_css_class("start-host")
        names.append(user)
        names.append(host)
        head.append(names)
        return head

    def _body(self):
        body = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=0)
        left = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        left.set_size_request(356, -1)
        programs = Gtk.Label(label="Programs", xalign=0)
        programs.add_css_class("start-section")
        left.append(programs)

        self.list = Gtk.ListBox()
        self.list.add_css_class("start-list")
        self.list.set_selection_mode(Gtk.SelectionMode.SINGLE)
        self.list.set_activate_on_single_click(True)
        self.list.connect("row-activated", self._activate_row)
        self.list_scroll = Gtk.ScrolledWindow()
        self.list_scroll.set_policy(Gtk.PolicyType.NEVER,
                                    Gtk.PolicyType.AUTOMATIC)
        self.list_scroll.set_child(self.list)
        left.append(self.list_scroll)
        body.append(left)

        side = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        side.add_css_class("start-side")
        side.set_size_request(190, -1)
        places = Gtk.Label(label="Places", xalign=0)
        places.add_css_class("start-section")
        side.append(places)
        home = os.path.expanduser("~")
        for label, icon_name, argv in (
                ("Home", "user-home", ["pcmanfm", home]),
                ("Projects", "folder", ["pcmanfm",
                                        os.path.join(home, "projects")]),
                ("Terminal", "utilities-terminal", ["foot"]),
                ("Files", "system-file-manager", ["pcmanfm"]),
                ("Settings", "preferences-system", ["reich-settings"])):
            side.append(self._side_button(label, icon_name, argv))
        side.append(Gtk.Separator())
        for label, icon_name, argv in (
                ("Restart desktop", "view-refresh", ["reichdesk", "restart"]),
                ("Close session", "application-exit",
                 ["reichdesk", "stop"])):
            side.append(self._side_button(label, icon_name, argv))
        body.append(side)
        return body

    def _side_button(self, label, icon_name, argv):
        button = Gtk.Button()
        row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        row.append(_icon(icon_name, 16))
        row.append(Gtk.Label(label=label, xalign=0))
        button.set_child(row)
        button.connect("clicked", lambda *_: self._run(argv))
        return button

    def _footer(self):
        foot = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        foot.add_css_class("start-foot")
        self.entry = Gtk.SearchEntry()
        self.entry.set_placeholder_text("Search programs and files…")
        self.entry.set_hexpand(True)
        self.entry.connect("search-changed", lambda *_: self.refill())
        foot.append(self.entry)
        power = Gtk.Button(label="\u23fb")
        power.add_css_class("start-power")
        power.set_tooltip_text("Power")
        power.connect("clicked", self._show_power)
        foot.append(power)
        return foot

    # ------------------------------------------------------------------
    # Lifecycle

    def show(self):
        self.ensure()
        if self.win.get_visible():
            return
        self.all = reich_apps.scan()
        self.entry.set_text("")
        self.refill()
        for name in ("hide_calendar", "hide_session_menu",
                     "hide_notify_history"):
            callback = getattr(self.host, name, None)
            if callback is not None:
                callback()
        task_menu = getattr(self.host, "task_menu", None)
        if task_menu is not None:
            task_menu.hide()
        LayerShell.set_keyboard_mode(self.win,
                                     LayerShell.KeyboardMode.EXCLUSIVE)
        self.win.present()
        self.entry.grab_focus()

    def hide(self):
        if self.win is None or not self.win.get_visible():
            return
        if self.power_pop is not None:
            self.power_pop.popdown()
            self.power_pop = None
        LayerShell.set_keyboard_mode(self.win,
                                     LayerShell.KeyboardMode.NONE)
        self.win.set_visible(False)
        if self.on_hide is not None:
            self.on_hide()

    def toggle(self):
        if self.win is not None and self.win.get_visible():
            self.hide()
        else:
            self.show()

    # ------------------------------------------------------------------
    # Programs and actions

    def refill(self):
        query = self.entry.get_text().strip().lower()
        child = self.list.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self.list.remove(child)
            child = nxt
        self.rows = []
        for entry in self.all:
            if query and query not in entry["name"].lower():
                continue
            row = Gtk.ListBoxRow()
            row.add_css_class("start-item")
            row.entry = entry
            box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
            box.append(_icon(entry["icon"], 18))
            box.append(Gtk.Label(label=entry["name"], xalign=0))
            row.set_child(box)
            self.list.append(row)
            self.rows.append(row)
            if len(self.rows) >= 100:
                break
        first = self.list.get_row_at_index(0)
        if first is not None:
            self.list.select_row(first)

    def _activate_row(self, _listbox, row):
        entry = getattr(row, "entry", None)
        if entry is not None and reich_apps.launch(entry):
            self.hide()

    def _selected_index(self, delta):
        row = self.list.get_selected_row()
        index = row.get_index() if row is not None else -1
        index = max(0, min(len(self.rows) - 1, index + delta))
        target = self.list.get_row_at_index(index)
        if target is not None:
            self.list.select_row(target)

    def _run(self, argv):
        try:
            subprocess.Popen(argv, start_new_session=True)
        except OSError:
            return
        self.hide()

    def _show_power(self, button):
        if self.power_pop is not None:
            self.power_pop.popdown()
            self.power_pop = None
            return
        pop = Gtk.Popover()
        pop.add_css_class("start-power-menu")
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        for label, command in (("Restart desktop", "restart"),
                               ("Close session", "stop")):
            row = Gtk.Button(label=label)
            row.connect("clicked",
                        lambda _b, cmd=command: self._run(["reichdesk", cmd]))
            box.append(row)
        pop.set_child(box)
        pop.set_parent(button)
        pop.connect("closed", lambda *_: setattr(self, "power_pop", None))
        pop.popup()
        self.power_pop = pop

    def _on_backdrop(self, _gesture, _n, x, y):
        ok, rect = self.card.compute_bounds(self.win)
        if ok and rect.contains(x, y):
            return
        self.hide()

    def _on_key(self, _controller, keyval, _keycode, _state):
        if keyval == Gdk.KEY_Escape:
            self.hide()
            return True
        if keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            row = self.list.get_selected_row()
            if row is not None:
                self._activate_row(self.list, row)
            return True
        if keyval == Gdk.KEY_Down:
            self._selected_index(1)
            return True
        if keyval == Gdk.KEY_Up:
            self._selected_index(-1)
            return True
        return False
