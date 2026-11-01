"""MPRIS2 D-Bus interface so desktop media keys / GNOME media controls work."""
from gi.repository import Gio, GLib

XML = """
<node>
 <interface name="org.mpris.MediaPlayer2">
  <method name="Raise"/><method name="Quit"/>
  <property name="CanQuit" type="b" access="read"/>
  <property name="CanRaise" type="b" access="read"/>
  <property name="HasTrackList" type="b" access="read"/>
  <property name="Identity" type="s" access="read"/>
  <property name="DesktopEntry" type="s" access="read"/>
  <property name="SupportedUriSchemes" type="as" access="read"/>
  <property name="SupportedMimeTypes" type="as" access="read"/>
 </interface>
 <interface name="org.mpris.MediaPlayer2.Player">
  <method name="Next"/><method name="Previous"/><method name="Pause"/>
  <method name="PlayPause"/><method name="Stop"/><method name="Play"/>
  <method name="Seek"><arg direction="in" name="Offset" type="x"/></method>
  <method name="SetPosition"><arg direction="in" name="TrackId" type="o"/><arg direction="in" name="Position" type="x"/></method>
  <method name="OpenUri"><arg direction="in" name="Uri" type="s"/></method>
  <signal name="Seeked"><arg name="Position" type="x"/></signal>
  <property name="PlaybackStatus" type="s" access="read"/>
  <property name="LoopStatus" type="s" access="readwrite"/>
  <property name="Rate" type="d" access="readwrite"/>
  <property name="Shuffle" type="b" access="readwrite"/>
  <property name="Metadata" type="a{sv}" access="read"/>
  <property name="Volume" type="d" access="readwrite"/>
  <property name="Position" type="x" access="read"/>
  <property name="MinimumRate" type="d" access="read"/>
  <property name="MaximumRate" type="d" access="read"/>
  <property name="CanGoNext" type="b" access="read"/>
  <property name="CanGoPrevious" type="b" access="read"/>
  <property name="CanPlay" type="b" access="read"/>
  <property name="CanPause" type="b" access="read"/>
  <property name="CanSeek" type="b" access="read"/>
  <property name="CanControl" type="b" access="read"/>
 </interface>
</node>"""

PATH = '/org/mpris/MediaPlayer2'
IFACE = 'org.mpris.MediaPlayer2'
PIFACE = 'org.mpris.MediaPlayer2.Player'


class Mpris:
    def __init__(self, app):
        self.app = app
        self.conn = None
        self.track_n = 0
        self._ids = []
        self.node = Gio.DBusNodeInfo.new_for_xml(XML)
        Gio.bus_own_name(Gio.BusType.SESSION, 'org.mpris.MediaPlayer2.wavedeck',
                         Gio.BusNameOwnerFlags.NONE, self._on_bus, None, None)

    def _on_bus(self, conn, name):
        self.conn = conn
        for iface in self.node.interfaces:
            self._ids.append(conn.register_object(PATH, iface, self._call, self._get, self._set))

    # --------------------------------------------------------------- props
    def _status(self):
        return {'playing': 'Playing', 'paused': 'Paused'}.get(self.app.engine.state, 'Stopped')

    def _metadata(self):
        e = self.app.pl.current
        md = {'mpris:trackid': GLib.Variant('o', '/org/wavedeck/track/%d' % self.track_n)}
        if e:
            md['xesam:title'] = GLib.Variant('s', self.app.engine.tags.get('title') or e.title or e.display)
            art = self.app.engine.tags.get('artist') or e.artist
            if art:
                md['xesam:artist'] = GLib.Variant('as', [art])
            if e.album:
                md['xesam:album'] = GLib.Variant('s', e.album)
            md['xesam:url'] = GLib.Variant('s', e.uri)
            if e.length and e.length > 0:
                md['mpris:length'] = GLib.Variant('x', int(e.length * 1e6))
        return md

    def _props(self, iface):
        a = self.app
        if iface == IFACE:
            return {
                'CanQuit': GLib.Variant('b', True), 'CanRaise': GLib.Variant('b', True),
                'HasTrackList': GLib.Variant('b', False), 'Identity': GLib.Variant('s', 'Wavedeck'),
                'DesktopEntry': GLib.Variant('s', 'wavedeck'),
                'SupportedUriSchemes': GLib.Variant('as', ['file', 'http', 'https']),
                'SupportedMimeTypes': GLib.Variant('as', ['audio/mpeg', 'audio/flac', 'audio/ogg', 'audio/x-wav']),
            }
        return {
            'PlaybackStatus': GLib.Variant('s', self._status()),
            'LoopStatus': GLib.Variant('s', 'Playlist' if a.cfg['repeat'] else 'None'),
            'Rate': GLib.Variant('d', 1.0), 'MinimumRate': GLib.Variant('d', 1.0),
            'MaximumRate': GLib.Variant('d', 1.0),
            'Shuffle': GLib.Variant('b', a.cfg['shuffle']),
            'Metadata': GLib.Variant('a{sv}', self._metadata()),
            'Volume': GLib.Variant('d', a.cfg['volume']),
            'Position': GLib.Variant('x', int(a.engine.position() * 1e6)),
            'CanGoNext': GLib.Variant('b', True), 'CanGoPrevious': GLib.Variant('b', True),
            'CanPlay': GLib.Variant('b', True), 'CanPause': GLib.Variant('b', True),
            'CanSeek': GLib.Variant('b', True), 'CanControl': GLib.Variant('b', True),
        }

    def _get(self, conn, sender, path, iface, prop):
        return self._props(iface).get(prop)

    def _set(self, conn, sender, path, iface, prop, value):
        a = self.app
        v = value.unpack()
        if prop == 'Volume':
            a.set_volume(max(0.0, min(1.0, v)))
        elif prop == 'Shuffle':
            if bool(v) != a.cfg['shuffle']:
                a.toggle_shuffle()
        elif prop == 'LoopStatus':
            want = v != 'None'
            if want != a.cfg['repeat']:
                a.toggle_repeat()
        return True

    def _call(self, conn, sender, path, iface, method, params, inv):
        a = self.app
        try:
            if method == 'Raise':
                a.win.present()
            elif method == 'Quit':
                a.quit_app()
            elif method == 'Next':
                a.next_track()
            elif method == 'Previous':
                a.prev_track()
            elif method == 'Pause':
                if a.engine.state == 'playing':
                    a.engine.pause()
            elif method == 'PlayPause':
                if a.engine.state == 'playing':
                    a.engine.pause()
                else:
                    a.play()
            elif method == 'Stop':
                a.stop()
            elif method == 'Play':
                a.play()
            elif method == 'Seek':
                off = params.unpack()[0]
                a.engine.seek(a.engine.position() + off / 1e6)
            elif method == 'SetPosition':
                pos = params.unpack()[1]
                a.engine.seek(pos / 1e6)
            elif method == 'OpenUri':
                a.open_paths([params.unpack()[0]], replace=True)
        finally:
            inv.return_value(None)

    # --------------------------------------------------------------- notify
    def changed(self, *names):
        if not self.conn:
            return
        props = self._props(PIFACE)
        d = {n: props[n] for n in names if n in props}
        if not d:
            return
        self.conn.emit_signal(None, PATH, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
                              GLib.Variant('(sa{sv}as)', (PIFACE, d, [])))

    def new_track(self):
        self.track_n += 1
        self.changed('Metadata', 'PlaybackStatus')
