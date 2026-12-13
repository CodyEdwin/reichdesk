"""StatusNotifier (SNI) tray host for the ReichArch panel.

Owns org.kde.StatusNotifierWatcher on the session bus, creates proxies for
registered items and renders 22 px icons in a Gtk.Box. Left click activates,
right click opens the item's com.canonical.dbusmenu as a layer-shell card (no
Gtk.Popover: a popover on a layer surface produces a parentless xdg popup).
Kept separate from the panel so the D-Bus/proxy details do not leak into layout
code.

Limitations: menus are rebuilt on every open (LayoutUpdated is not followed
live), submenus are positioned by card/row geometry for the primary output, and
there is no keyboard navigation or outside-click grab yet.
"""
import gi

gi.require_version("Gdk", "4.0")
gi.require_version("Gtk", "4.0")
gi.require_version("GdkPixbuf", "2.0")
gi.require_version("Gtk4LayerShell", "1.0")
from gi.repository import (Gdk, GdkPixbuf, Gio, GLib, Gtk,
                           Gtk4LayerShell as LayerShell)

WATCHER_NAME = "org.kde.StatusNotifierWatcher"
WATCHER_PATH = "/StatusNotifierWatcher"
ITEM_INTERFACE = "org.kde.StatusNotifierItem"
ITEM_PATH = "/StatusNotifierItem"
MENU_INTERFACE = "com.canonical.dbusmenu"
MENU_WIDTH = 210

WATCHER_XML = """
<node>
  <interface name="org.kde.StatusNotifierWatcher">
    <method name="RegisterStatusNotifierItem">
      <arg type="s" direction="in"/>
    </method>
    <method name="RegisterStatusNotifierHost">
      <arg type="s" direction="in"/>
    </method>
    <property name="RegisteredStatusNotifierItems" type="as" access="read"/>
    <property name="IsStatusNotifierHostRegistered" type="b" access="read"/>
    <property name="ProtocolVersion" type="i" access="read"/>
    <signal name="StatusNotifierItemRegistered"><arg type="s"/></signal>
    <signal name="StatusNotifierItemUnregistered"><arg type="s"/></signal>
    <signal name="StatusNotifierHostRegistered"/>
  </interface>
</node>
"""

MENU_XML = """
<node>
  <interface name="com.canonical.dbusmenu">
    <method name="GetLayout">
      <arg type="i" direction="in"/><arg type="i" direction="in"/>
      <arg type="as" direction="in"/>
      <arg type="u" direction="out"/>
      <arg type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="AboutToShow">
      <arg type="i" direction="in"/><arg type="b" direction="out"/>
    </method>
    <method name="Event">
      <arg type="i" direction="in"/><arg type="s" direction="in"/>
      <arg type="v" direction="in"/><arg type="u" direction="in"/>
    </method>
    <signal name="LayoutUpdated"><arg type="u"/><arg type="i"/></signal>
  </interface>
</node>
"""

ITEM_XML = """
<node>
  <interface name="org.kde.StatusNotifierItem">
    <method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="ContextMenu"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="Scroll"><arg type="i" direction="in"/><arg type="s" direction="in"/></method>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <signal name="NewIcon"/>
    <signal name="NewTitle"/>
    <signal name="NewStatus"><arg type="s"/></signal>
    <signal name="NewToolTip"/>
  </interface>
</node>
"""


def _argb_to_pixbuf(width, height, data):
    """SNI IconPixmap is ARGB32 in network byte order; GdkPixbuf wants RGBA."""
    if width <= 0 or height <= 0:
        return None
    raw = bytes(data)
    if len(raw) < width * height * 4:
        return None
    rgba = bytearray(width * height * 4)
    for i in range(width * height):
        src = i * 4
        dst = i * 4
        rgba[dst] = raw[src + 1]
        rgba[dst + 1] = raw[src + 2]
        rgba[dst + 2] = raw[src + 3]
        rgba[dst + 3] = raw[src]
    return GdkPixbuf.Pixbuf.new_from_bytes(
        GLib.Bytes.new(bytes(rgba)), GdkPixbuf.Colorspace.RGB, True, 8,
        width, height, width * 4)


class TrayItem:
    def __init__(self, tray, service, path):
        self.tray = tray
        self.service = service
        self.path = path
        self.button = None
        self.proxy = None
        self.pixbuf_data = None
        self.owner_id = 0
        self.create_proxy()

    def create_proxy(self):
        try:
            info = Gio.DBusNodeInfo.new_for_xml(ITEM_XML).interfaces[0]
            self.proxy = Gio.DBusProxy.new_for_bus_sync(
                Gio.BusType.SESSION, Gio.DBusProxyFlags.NONE, info,
                self.service, self.path, ITEM_INTERFACE, None)
        except GLib.Error:
            self.proxy = None
            return
        self.proxy.connect("g-signal", self.on_signal)
        self.button = Gtk.Button()
        self.button.add_css_class("tray")
        self.button.set_tooltip_text(self.text())
        self.button.connect("clicked", self.activate)
        gesture = Gtk.GestureClick()
        gesture.set_button(3)
        gesture.connect("pressed", self.context_menu)
        self.button.add_controller(gesture)
        self.refresh()
        self.tray.box.append(self.button)
        self.owner_id = Gio.bus_watch_name_on_connection(
            self.tray.conn, self.service, Gio.BusNameWatcherFlags.NONE,
            None, self.on_vanished)

    def text(self):
        if self.proxy is None:
            return "Tray item"
        title = self.prop("Title")
        ident = self.prop("Id")
        return title or ident or self.service

    def prop(self, name):
        try:
            value = self.proxy.get_cached_property(name)
        except Exception:
            return None
        return value.unpack() if value is not None else None

    def refresh(self):
        if self.button is None or self.proxy is None:
            return
        image = None
        pixmaps = self.prop("IconPixmap") or []
        # Prefer the largest pixmap; fall back to a themed icon name.
        best = None
        for entry in pixmaps:
            try:
                width, height, data = entry
            except (TypeError, ValueError):
                continue
            if best is None or width * height > best[0] * best[1]:
                best = (width, height, data)
        if best is not None:
            pixbuf = _argb_to_pixbuf(*best)
            if pixbuf is not None:
                scaled = pixbuf.scale_simple(22, 22,
                                             GdkPixbuf.InterpType.BILINEAR)
                image = Gtk.Image.new_from_pixbuf(scaled)
        if image is None:
            name = self.prop("IconName") or "application-x-executable"
            image = Gtk.Image.new_from_icon_name(name)
            image.set_pixel_size(22)
        self.button.set_child(image)
        self.button.set_tooltip_text(self.text())

    def on_signal(self, proxy, sender, signal, params):
        if signal in ("NewIcon", "NewTitle", "NewStatus", "NewToolTip"):
            self.refresh()

    def activate(self, _button):
        if self.proxy is not None:
            try:
                self.proxy.call_sync("Activate", GLib.Variant("(ii)", (0, 0)),
                                     Gio.DBusCallFlags.NONE, 1000, None)
            except GLib.Error:
                pass

    def context_menu(self, _gesture, _n, _x, _y):
        self.tray.menu.toggle(self, self.button)

    def request_context_menu(self):
        """Fallback for items without a dbusmenu: let the app draw its own."""
        if self.proxy is not None:
            try:
                self.proxy.call_sync("ContextMenu", GLib.Variant("(ii)", (0, 0)),
                                     Gio.DBusCallFlags.NONE, 1000, None)
            except GLib.Error:
                pass

    def on_vanished(self, connection, name):
        self.tray.remove(self)

    def destroy(self):
        if self.owner_id:
            Gio.bus_unwatch_name(self.owner_id)
            self.owner_id = 0
        if self.button is not None:
            self.tray.box.remove(self.button)
            self.button = None
        self.proxy = None


class MenuNode:
    """One com.canonical.dbusmenu node: id, property dict, child nodes."""

    __slots__ = ("ident", "props", "children")

    def __init__(self, ident, props, children):
        self.ident = ident
        self.props = props or {}
        self.children = children or []

    @property
    def separator(self):
        return self.props.get("type") == "separator"

    @property
    def visible(self):
        return self.props.get("visible", True)

    @property
    def label(self):
        # dbusmenu labels use '_' mnemonics; the panel has no key handling.
        return str(self.props.get("label") or "").replace("_", "").strip()


def _menu_node(value):
    """Convert an unpacked (ia{sv}av) tuple (recursively) to MenuNode."""
    if not isinstance(value, tuple) or len(value) != 3:
        return None
    ident, props, kids = value
    children = []
    for child in kids:
        node = _menu_node(child)
        if node is not None:
            children.append(node)
    try:
        return MenuNode(int(ident), props, children)
    except (TypeError, ValueError):
        return None


class TrayMenu:
    """Renders dbusmenu layouts as layer-shell cards beside the tray icon.

    Cards are separate OVERLAY layer surfaces, one per submenu depth. They are
    destroyed on close, so no listener or surface survives a menu session.
    """

    def __init__(self, tray):
        self.tray = tray
        self.item = None
        self.proxy = None
        self.proxy_key = None
        self.cards = {}
        self.geometry = {}
        self.hover = set()
        self.close_id = 0

    # -- D-Bus -----------------------------------------------------------

    def _ensure_proxy(self, item, path):
        key = (item.service, path)
        if self.proxy is not None and self.proxy_key == key:
            return self.proxy
        try:
            info = Gio.DBusNodeInfo.new_for_xml(MENU_XML).interfaces[0]
            self.proxy = Gio.DBusProxy.new_for_bus_sync(
                Gio.BusType.SESSION, Gio.DBusProxyFlags.NONE, info,
                item.service, path, MENU_INTERFACE, None)
            self.proxy_key = key
        except GLib.Error:
            self.proxy = None
            self.proxy_key = None
        return self.proxy

    def _about_to_show(self, ident):
        if self.proxy is None:
            return
        try:
            self.proxy.call_sync("AboutToShow", GLib.Variant("(i)", (ident,)),
                                 Gio.DBusCallFlags.NONE, 1000, None)
        except GLib.Error:
            pass

    def _layout(self, ident):
        if self.proxy is None:
            return None
        try:
            result = self.proxy.call_sync(
                "GetLayout", GLib.Variant("(iias)", (ident, -1, [])),
                Gio.DBusCallFlags.NONE, 1500, None)
        except GLib.Error:
            return None
        try:
            _revision, root = result.unpack()
        except (TypeError, ValueError):
            return None
        return _menu_node(root)

    # -- open/close -----------------------------------------------------

    def toggle(self, item, anchor):
        if self.item is item and self.cards:
            self.close()
            return
        self.open(item, anchor)

    def open(self, item, anchor):
        self.close()
        path = item.prop("Menu") or "/"
        if path in ("", "/") or item.prop("ItemIsMenu"):
            item.request_context_menu()
            return
        if self._ensure_proxy(item, path) is None:
            item.request_context_menu()
            return
        self.item = item
        self._about_to_show(0)
        root = self._layout(0)
        if root is None or not root.children:
            self.item = None
            item.request_context_menu()
            return
        left, top = self._anchor(anchor)
        self._show_card(root, left, top, 0)

    def close(self):
        if self.close_id:
            GLib.source_remove(self.close_id)
            self.close_id = 0
        for depth in sorted(self.cards):
            self._hide_card(depth)
        self.cards.clear()
        self.geometry.clear()
        self.hover.clear()
        self.item = None

    def item_gone(self, item):
        if self.item is item:
            self.close()

    def _hide_card(self, depth):
        win = self.cards.pop(depth, None)
        self.geometry.pop(depth, None)
        if win is not None:
            self.hover.discard(win)
            win.destroy()

    # -- geometry -------------------------------------------------------

    def _anchor(self, anchor):
        display = Gdk.Display.get_default()
        width, height = 1280, 800
        if display is not None:
            monitor = display.get_monitors().get_item(0)
            if monitor is not None:
                geometry = monitor.get_geometry()
                width, height = geometry.width, geometry.height
        left, top = 0, 34
        root = anchor.get_root() if anchor is not None else None
        if root is not None:
            found, rect = anchor.compute_bounds(root)
            if found:
                left = int(rect.origin.x + rect.size.width) - MENU_WIDTH
                top = int(rect.origin.y + rect.size.height) + 2
        left = max(0, min(left, width - MENU_WIDTH - 4))
        top = max(0, min(top, height - 120))
        return left, top

    # -- rendering ------------------------------------------------------

    def _show_card(self, node, left, top, depth):
        self._hide_card(depth)
        win = Gtk.Window(application=self.tray.app)
        win.set_decorated(False)
        LayerShell.init_for_window(win)
        LayerShell.set_namespace(win, "reich-tray-menu")
        LayerShell.set_layer(win, LayerShell.Layer.OVERLAY)
        LayerShell.set_anchor(win, LayerShell.Edge.TOP, True)
        LayerShell.set_anchor(win, LayerShell.Edge.LEFT, True)
        LayerShell.set_margin(win, LayerShell.Edge.LEFT, left)
        LayerShell.set_margin(win, LayerShell.Edge.TOP, top)
        LayerShell.set_exclusive_zone(win, 0)
        LayerShell.set_keyboard_mode(win, LayerShell.KeyboardMode.NONE)
        win.set_default_size(MENU_WIDTH, -1)

        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        box.add_css_class("tray-menu")
        if node.label:
            title = Gtk.Label(label=node.label)
            title.add_css_class("tray-menu-title")
            title.set_xalign(0)
            box.append(title)
        rows = 0
        for child in node.children:
            if child.separator:
                box.append(Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL))
            elif child.visible:
                box.append(self._row(child, win, depth))
                rows += 1
        if rows == 0:
            win.destroy()
            return
        win.set_child(box)
        motion = Gtk.EventControllerMotion()
        motion.connect("enter", lambda *_: self._enter(win))
        motion.connect("leave", lambda *_: self._leave(win))
        win.add_controller(motion)
        win.present()
        self.cards[depth] = win
        self.geometry[depth] = (left, top)

    def _row(self, node, win, depth):
        label = node.label
        toggle = node.props.get("toggle-type")
        if toggle in ("checkmark", "radio"):
            state = node.props.get("toggle-state") == 1
            mark = ("●" if state else "○") if toggle == "radio" \
                else ("✓" if state else " ")
            label = "%s  %s" % (mark, label)
        submenu = bool(node.children) or \
            node.props.get("children-display") == "submenu"
        if submenu:
            label = label + "   ▸"

        text = Gtk.Label(label=label)
        text.set_xalign(0)
        text.set_hexpand(True)
        icon = node.props.get("icon-name")
        if icon:
            content = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            image = Gtk.Image.new_from_icon_name(icon)
            image.set_pixel_size(16)
            content.append(image)
            content.append(text)
            button = Gtk.Button()
            button.set_child(content)
        else:
            button = Gtk.Button()
            button.set_child(text)
        button.set_halign(Gtk.Align.FILL)
        button.set_sensitive(bool(node.props.get("enabled", True)))
        if submenu:
            button.connect("clicked", self._on_submenu, node, win, depth)
        else:
            button.connect("clicked", self._on_action, node)
        return button

    def _on_action(self, _button, node):
        proxy = self.proxy
        if proxy is not None:
            event = GLib.Variant.new_tuple(
                GLib.Variant("i", node.ident),
                GLib.Variant("s", "clicked"),
                GLib.Variant.new_variant(GLib.Variant("i", 0)),
                GLib.Variant("u", 0))
            try:
                proxy.call("Event", event, Gio.DBusCallFlags.NONE, 1000,
                           None, None)
            except GLib.Error:
                pass
        self.close()

    def _on_submenu(self, button, node, win, depth):
        if self.item is None:
            return
        self._about_to_show(node.ident)
        child = self._layout(node.ident)
        if child is None or not child.children:
            return
        for deeper in [d for d in self.cards if d > depth + 1]:
            self._hide_card(deeper)
        found, rect = button.compute_bounds(win)
        base_left, base_top = self.geometry.get(depth, (0, 0))
        left = base_left + MENU_WIDTH - 6
        top = base_top + (int(rect.origin.y) if found else 0) - 4
        display = Gdk.Display.get_default()
        if display is not None:
            monitor = display.get_monitors().get_item(0)
            if monitor is not None:
                width = monitor.get_geometry().width
                left = max(0, min(left, width - MENU_WIDTH - 4))
        self._show_card(child, left, top, depth + 1)

    # -- hover lifetime -------------------------------------------------

    def _enter(self, win):
        if self.close_id:
            GLib.source_remove(self.close_id)
            self.close_id = 0
        self.hover.add(win)

    def _leave(self, win):
        self.hover.discard(win)
        if self.close_id:
            GLib.source_remove(self.close_id)
        # Grace period so moving between a parent card and its submenu does
        # not close the stack.
        self.close_id = GLib.timeout_add(250, self._maybe_close)

    def _maybe_close(self):
        self.close_id = 0
        if not self.hover:
            self.close()
        return False


class Tray:
    def __init__(self, app, box):
        self.app = app
        self.box = box
        self.items = {}
        self.conn = None
        try:
            self.conn = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        except GLib.Error:
            return
        if self.conn is None:
            return
        self.menu = TrayMenu(self)
        self.node = Gio.DBusNodeInfo.new_for_xml(WATCHER_XML)
        self.iface = self.node.interfaces[0]
        try:
            self.conn.register_object(WATCHER_PATH, self.iface,
                                      self.on_call, self.on_property, None)
            Gio.bus_own_name_on_connection(
                self.conn, WATCHER_NAME, Gio.BusNameOwnerFlags.NONE,
                None, None)
        except GLib.Error:
            self.conn = None

    def on_property(self, connection, sender, path, interface, name):
        if name == "RegisteredStatusNotifierItems":
            return GLib.Variant("as", list(self.items.keys()))
        if name == "IsStatusNotifierHostRegistered":
            return GLib.Variant("b", True)
        if name == "ProtocolVersion":
            return GLib.Variant("i", 0)
        return None

    def on_call(self, connection, sender, path, interface, method, params,
                invocation):
        if method == "RegisterStatusNotifierItem":
            (service,) = params.unpack()
            # Do not build the item proxy synchronously inside the method
            # handler: the client may still be blocked in its Register call and
            # cannot answer property reads until it enters its main loop.
            GLib.idle_add(self.register, service)
            invocation.return_value(None)
        elif method == "RegisterStatusNotifierHost":
            invocation.return_value(None)
        else:
            invocation.return_value(None)

    def register(self, service):
        if not service:
            return
        item_path = ITEM_PATH
        name = service
        if "/" in service:
            name, item_path = service.split("/", 1)
            item_path = "/" + item_path.lstrip("/")
        key = name + item_path
        if key in self.items:
            return
        item = TrayItem(self, name, item_path)
        if item.proxy is None or item.button is None:
            item.destroy()
            return
        self.items[key] = item
        try:
            self.conn.emit_signal(None, WATCHER_PATH,
                                  "org.kde.StatusNotifierWatcher",
                                  "StatusNotifierItemRegistered",
                                  GLib.Variant("(s)", (key,)))
        except GLib.Error:
            pass

    def remove(self, item):
        key = item.service + item.path
        self.items.pop(key, None)
        self.menu.item_gone(item)
        item.destroy()
        try:
            self.conn.emit_signal(None, WATCHER_PATH,
                                  "org.kde.StatusNotifierWatcher",
                                  "StatusNotifierItemUnregistered",
                                  GLib.Variant("(s)", (key,)))
        except GLib.Error:
            pass
