"""StatusNotifier (SNI) tray host for the ReichArch panel.

Owns org.kde.StatusNotifierWatcher on the session bus, creates proxies for
registered items and renders 22 px icons in a Gtk.Box. Left click activates,
right click asks the item for its context menu. Kept separate from the panel so
the D-Bus/proxy details do not leak into layout code.
"""
import gi

gi.require_version("Gtk", "4.0")
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, Gio, GLib, Gtk

WATCHER_NAME = "org.kde.StatusNotifierWatcher"
WATCHER_PATH = "/StatusNotifierWatcher"
ITEM_INTERFACE = "org.kde.StatusNotifierItem"
ITEM_PATH = "/StatusNotifierItem"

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
        item.destroy()
        try:
            self.conn.emit_signal(None, WATCHER_PATH,
                                  "org.kde.StatusNotifierWatcher",
                                  "StatusNotifierItemUnregistered",
                                  GLib.Variant("(s)", (key,)))
        except GLib.Error:
            pass
