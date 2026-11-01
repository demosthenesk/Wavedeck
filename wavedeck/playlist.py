"""Playlist model, metadata scanning and playlist file formats (M3U/M3U8/PLS/HTML)."""
import html
import os
import random
import re
import urllib.parse

import gi
gi.require_version('Gst', '1.0')
gi.require_version('GstPbutils', '1.0')
from gi.repository import Gst, GstPbutils, GLib, Gio

AUDIO_EXT = {
    'mp3', 'mp2', 'ogg', 'oga', 'opus', 'flac', 'wav', 'wave', 'aif', 'aiff', 'aifc', 'm4a', 'm4b',
    'aac', 'mp4', 'wma', 'ape', 'mpc', 'wv', 'tta', 'ac3', 'dts', 'mka', 'au', 'snd', 'spx',
    'mod', 'xm', 's3m', 'it', 'mid', 'midi', 'webm', 'caf', 'shn', 'tak', 'dsf', 'dff',
}
PLAYLIST_EXT = {'m3u', 'm3u8', 'pls'}


def ext_of(path):
    return os.path.splitext(path)[1][1:].lower()


def to_uri(path_or_uri):
    if re.match(r'^[a-zA-Z][a-zA-Z0-9+.-]*://', path_or_uri):
        return path_or_uri
    return Gio.File.new_for_path(os.path.abspath(path_or_uri)).get_uri()


def uri_to_path(uri):
    if uri.startswith('file://'):
        return Gio.File.new_for_uri(uri).get_path()
    return None


def natural_key(s):
    return [int(t) if t.isdigit() else t.lower() for t in re.split(r'(\d+)', s)]


def fmt_time(sec, hours=True):
    if sec is None or sec < 0:
        return ''
    sec = int(sec)
    h, rem = divmod(sec, 3600)
    m, s = divmod(rem, 60)
    if h and hours:
        return '%d:%02d:%02d' % (h, m, s)
    return '%d:%02d' % (h * 60 + m, s)


class Entry:
    __slots__ = ('uri', 'title', 'artist', 'album', 'length', 'scanned', 'selected', 'info', 'missing')

    def __init__(self, uri, title=None, length=-1):
        self.uri = uri
        self.title = title
        self.artist = None
        self.album = None
        self.length = length
        self.scanned = False
        self.selected = False
        self.info = {}
        self.missing = False

    @property
    def path(self):
        return uri_to_path(self.uri)

    @property
    def filename(self):
        p = self.path
        if p:
            return os.path.basename(p)
        return urllib.parse.unquote(self.uri.rstrip('/').rsplit('/', 1)[-1]) or self.uri

    @property
    def display(self):
        if self.title:
            if self.artist:
                return '%s - %s' % (self.artist, self.title)
            return self.title
        if self.path:
            return os.path.splitext(self.filename)[0]
        return self.uri

    @property
    def is_stream(self):
        return not self.uri.startswith('file://')


class Playlist:
    def __init__(self):
        self.items = []
        self.current = None
        self.shuffle = False
        self._order = []            # shuffle order of entries
        self._listeners = []
        self.scanner = Scanner(self)

    # ------------------------------------------------------------- events
    def connect(self, cb):
        self._listeners.append(cb)

    def changed(self):
        for cb in self._listeners:
            cb()

    # ------------------------------------------------------------- expansion
    def expand(self, paths_or_uris):
        out = []
        for p in paths_or_uris:
            uri = to_uri(p)
            path = uri_to_path(uri)
            if path is None:
                out.append(Entry(uri))
                continue
            if os.path.isdir(path):
                files = []
                for root, dirs, fs in os.walk(path):
                    dirs.sort(key=natural_key)
                    for f in fs:
                        if ext_of(f) in AUDIO_EXT:
                            files.append(os.path.join(root, f))
                files.sort(key=lambda f: natural_key(os.path.relpath(f, path)))
                out.extend(Entry(to_uri(f)) for f in files)
            elif ext_of(path) in PLAYLIST_EXT:
                out.extend(load_playlist(path))
            else:
                out.append(Entry(uri))
        return out

    def add(self, paths_or_uris, at=None):
        new = self.expand(paths_or_uris)
        return self.insert_entries(new, at)

    def insert_entries(self, new, at=None):
        if not new:
            return []
        if at is None or at > len(self.items):
            at = len(self.items)
        self.items[at:at] = new
        self._shuffle_insert(new)
        self.scanner.queue(new)
        self.changed()
        return new

    def clear(self):
        self.items = []
        self._order = []
        self.current = None
        self.changed()

    def remove(self, entries):
        rem = set(id(e) for e in entries)
        self.items = [e for e in self.items if id(e) not in rem]
        self._order = [e for e in self._order if id(e) not in rem]
        self.changed()

    def remove_selected(self):
        self.remove([e for e in self.items if e.selected])

    def crop_selected(self):
        self.remove([e for e in self.items if not e.selected])

    def remove_missing(self):
        miss = [e for e in self.items if e.path and not os.path.exists(e.path)]
        self.remove(miss)
        return len(miss)

    def index(self, entry):
        for i, e in enumerate(self.items):
            if e is entry:
                return i
        return -1

    # ------------------------------------------------------------- selection
    def selected(self):
        return [e for e in self.items if e.selected]

    def select_all(self, v=True):
        for e in self.items:
            e.selected = v
        self.changed()

    def invert_selection(self):
        for e in self.items:
            e.selected = not e.selected
        self.changed()

    def move_selected(self, delta):
        """Move the selected block by delta rows. Returns actual delta applied."""
        idx = [i for i, e in enumerate(self.items) if e.selected]
        if not idx or delta == 0:
            return 0
        delta = max(-idx[0], min(delta, len(self.items) - 1 - idx[-1]))
        if delta == 0:
            return 0
        it = self.items
        for _ in range(abs(delta)):
            rng = range(1, len(it)) if delta < 0 else range(len(it) - 2, -1, -1)
            for i in rng:
                j = i - 1 if delta < 0 else i + 1
                if it[i].selected and not it[j].selected:
                    it[i], it[j] = it[j], it[i]
        self.changed()
        return delta

    # ------------------------------------------------------------- sorting
    def sort(self, how):
        if how == 'title':
            self.items.sort(key=lambda e: natural_key(e.display))
        elif how == 'filename':
            self.items.sort(key=lambda e: natural_key(e.filename))
        elif how == 'path':
            self.items.sort(key=lambda e: natural_key(e.path or e.uri))
        elif how == 'reverse':
            self.items.reverse()
        elif how == 'random':
            random.shuffle(self.items)
        self.changed()

    # ------------------------------------------------------------- shuffle
    def set_shuffle(self, on):
        self.shuffle = on
        self.reshuffle()

    def reshuffle(self):
        order = list(self.items)
        random.shuffle(order)
        if self.current is not None and self.current in order:
            order.remove(self.current)
            order.insert(0, self.current)
        self._order = order

    def _shuffle_insert(self, new):
        if not self._order and not self.items[:-len(new)]:
            self.reshuffle()
            return
        cur = self._order.index(self.current) if self.current in self._order else -1
        for e in new:
            pos = random.randint(cur + 1, len(self._order))
            self._order.insert(pos, e)

    def _seq(self):
        if self.shuffle:
            if len(self._order) != len(self.items):
                self.reshuffle()
            return self._order
        return self.items

    def neighbour(self, step, wrap):
        seq = self._seq()
        if not seq:
            return None
        if self.current is None or self.current not in seq:
            return seq[0] if step > 0 else seq[-1]
        i = seq.index(self.current) + step
        if 0 <= i < len(seq):
            return seq[i]
        if not wrap:
            return None
        if self.shuffle and i >= len(seq):
            self.reshuffle()
            seq = self._order
            return seq[1] if len(seq) > 1 else seq[0]
        return seq[i % len(seq)]

    def total_length(self, entries=None):
        entries = self.items if entries is None else entries
        tot = 0
        unknown = False
        for e in entries:
            if e.length and e.length > 0:
                tot += e.length
            else:
                unknown = True
        return tot, unknown


class Scanner:
    """Asynchronous metadata reader built on GstPbutils.Discoverer."""

    def __init__(self, playlist):
        self.pl = playlist
        self.pending = {}
        self.queue_list = []
        self.busy = False
        self.disc = None
        self._notify_id = 0

    def _ensure(self):
        if self.disc is None:
            self.disc = GstPbutils.Discoverer.new(8 * Gst.SECOND)
            self.disc.connect('discovered', self._discovered)
            self.disc.connect('finished', self._finished)

    def queue(self, entries, force=False):
        for e in entries:
            if e.is_stream or (e.scanned and not force):
                continue
            self.pending.setdefault(e.uri, []).append(e)
            self.queue_list.append(e.uri)
        self._kick()

    def _kick(self):
        if self.busy or not self.queue_list:
            return
        self._ensure()
        self.busy = True
        self.disc.start()
        # feed in batches so the UI stays responsive
        batch, self.queue_list = self.queue_list[:200], self.queue_list[200:]
        for uri in batch:
            self.disc.discover_uri_async(uri)

    def _finished(self, disc):
        disc.stop()
        self.busy = False
        self._schedule_notify()
        if self.queue_list:
            GLib.idle_add(lambda: (self._kick(), False)[1])

    def _schedule_notify(self):
        if not self._notify_id:
            self._notify_id = GLib.timeout_add(250, self._notify)

    def _notify(self):
        self._notify_id = 0
        self.pl.changed()
        return False

    def _discovered(self, disc, info, err):
        uri = info.get_uri()
        entries = self.pending.pop(uri, [])
        if not entries:
            return
        res = info.get_result()
        data = {}
        title = artist = album = None
        length = -1
        if res == GstPbutils.DiscovererResult.OK:
            d = info.get_duration()
            if d and d > 0:
                length = d / Gst.SECOND
            tags = info.get_tags()
            if tags:
                for key in ('title', 'artist', 'album', 'genre', 'comment', 'audio-codec',
                            'album-artist', 'composer', 'container-format'):
                    ok, v = tags.get_string(key)
                    if ok and v:
                        data[key] = v
                ok, v = tags.get_uint('track-number')
                if ok:
                    data['track-number'] = v
                ok, dt = tags.get_date_time('datetime')
                if ok and dt:
                    data['year'] = dt.get_year()
            title, artist, album = data.get('title'), data.get('artist'), data.get('album')
            streams = info.get_audio_streams()
            if streams:
                a = streams[0]
                data['bitrate'] = a.get_bitrate() or a.get_max_bitrate()
                data['rate'] = a.get_sample_rate()
                data['channels'] = a.get_channels()
                data['depth'] = a.get_depth()
        else:
            for e in entries:
                if e.path and not os.path.exists(e.path):
                    e.missing = True
        for e in entries:
            e.scanned = True
            if title:
                e.title = title
            if artist:
                e.artist = artist
            if album:
                e.album = album
            if length > 0:
                e.length = length
            e.info.update(data)
        self._schedule_notify()


# ---------------------------------------------------------------- file formats
def _resolve(base_dir, ref):
    ref = ref.strip()
    if re.match(r'^[a-zA-Z][a-zA-Z0-9+.-]*://', ref):
        return ref
    ref = ref.replace('\\', '/')
    if not os.path.isabs(ref):
        ref = os.path.normpath(os.path.join(base_dir, ref))
    return to_uri(ref)


def load_playlist(path):
    base = os.path.dirname(os.path.abspath(path))
    try:
        with open(path, 'rb') as f:
            raw = f.read()
    except OSError:
        return []
    try:
        txt = raw.decode('utf-8-sig')
    except UnicodeDecodeError:
        txt = raw.decode('latin-1')
    out = []
    if ext_of(path) == 'pls' or txt.lstrip().lower().startswith('[playlist]'):
        files, titles, lens = {}, {}, {}
        for line in txt.splitlines():
            m = re.match(r'^\s*(File|Title|Length)(\d+)\s*=\s*(.*)$', line, re.I)
            if not m:
                continue
            k, n, v = m.group(1).lower(), int(m.group(2)), m.group(3)
            {'file': files, 'title': titles, 'length': lens}[k][n] = v
        for n in sorted(files):
            e = Entry(_resolve(base, files[n]), titles.get(n))
            try:
                e.length = float(lens.get(n, -1))
            except ValueError:
                pass
            out.append(e)
        return out
    title = None
    length = -1
    for line in txt.splitlines():
        line = line.strip()
        if not line:
            continue
        if line.startswith('#'):
            m = re.match(r'#EXTINF:\s*(-?\d+)[^,]*,(.*)$', line)
            if m:
                length = float(m.group(1))
                title = m.group(2).strip() or None
            continue
        e = Entry(_resolve(base, line))
        if title:
            e.title = title
        e.length = length
        out.append(e)
        title, length = None, -1
    return out


def save_playlist(path, entries):
    if ext_of(path) == 'pls':
        lines = ['[playlist]']
        for i, e in enumerate(entries, 1):
            lines.append('File%d=%s' % (i, e.path or e.uri))
            lines.append('Title%d=%s' % (i, e.display))
            lines.append('Length%d=%d' % (i, int(e.length) if e.length and e.length > 0 else -1))
        lines += ['NumberOfEntries=%d' % len(entries), 'Version=2']
    else:
        lines = ['#EXTM3U']
        for e in entries:
            lines.append('#EXTINF:%d,%s' % (int(e.length) if e.length and e.length > 0 else -1, e.display))
            lines.append(e.path or e.uri)
    with open(path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')


def html_playlist(entries, app_name):
    tot = sum(e.length for e in entries if e.length and e.length > 0)
    rows = '\n'.join('<li><span class="n">%d.</span> %s <span class="t">%s</span></li>' % (
        i, html.escape(e.display), fmt_time(e.length) if e.length and e.length > 0 else '')
        for i, e in enumerate(entries, 1))
    return """<!doctype html><html><head><meta charset="utf-8"><title>%(app)s playlist</title>
<style>body{background:#16181b;color:#d8d2c4;font:14px/1.5 system-ui,sans-serif;max-width:760px;margin:2em auto;padding:0 1em}
h1{color:#ffb000;font-weight:600}ol{list-style:none;padding:0}li{padding:3px 6px;border-bottom:1px solid #2a2d33;display:flex;gap:.5em}
.n{color:#8a8578;min-width:3em;text-align:right}.t{margin-left:auto;color:#ffb000;font-variant-numeric:tabular-nums}</style></head>
<body><h1>%(app)s playlist</h1><p>%(n)d tracks &middot; %(tot)s total</p><ol>
%(rows)s
</ol></body></html>""" % dict(app=html.escape(app_name), n=len(entries), tot=fmt_time(tot), rows=rows)
