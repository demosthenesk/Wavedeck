"""Standard GTK dialogs: URL, jump-to-file, jump-to-time, file info, prefs, bookmarks, prompts."""
import os

from gi.repository import Gtk, Gdk, Pango

from .playlist import fmt_time, AUDIO_EXT, PLAYLIST_EXT


def _dialog(parent, title, buttons=(('_Cancel', Gtk.ResponseType.CANCEL), ('_OK', Gtk.ResponseType.OK))):
    d = Gtk.Dialog(title=title, transient_for=parent, modal=True)
    for lab, resp in buttons:
        d.add_button(lab, resp)
    d.set_default_response(buttons[-1][1])
    box = d.get_content_area()
    box.set_spacing(8)
    box.set_border_width(10)
    return d, box


def prompt(parent, title, label, default=''):
    d, box = _dialog(parent, title)
    box.add(Gtk.Label(label=label, xalign=0))
    ent = Gtk.Entry(text=default, activates_default=True, width_chars=40)
    box.add(ent)
    d.show_all()
    r = d.run()
    val = ent.get_text().strip()
    d.destroy()
    return val if r == Gtk.ResponseType.OK and val else None


def choose(parent, title, items):
    d, box = _dialog(parent, title)
    store = Gtk.ListStore(str)
    for it in items:
        store.append([it])
    tv = Gtk.TreeView(model=store, headers_visible=False)
    tv.append_column(Gtk.TreeViewColumn('', Gtk.CellRendererText(), text=0))
    tv.connect('row-activated', lambda *a: d.response(Gtk.ResponseType.OK))
    sw = Gtk.ScrolledWindow(min_content_height=260, min_content_width=280)
    sw.add(tv)
    box.pack_start(sw, True, True, 0)
    d.show_all()
    if items:
        tv.set_cursor(Gtk.TreePath(0))
    r = d.run()
    model, it = tv.get_selection().get_selected()
    val = model[it][0] if it and r == Gtk.ResponseType.OK else None
    d.destroy()
    return val


def file_chooser(parent, title, action, multiple=False, filters=('audio',), save_name=None, folder=None):
    fc = Gtk.FileChooserNative.new(title, parent, action, None, None)
    fc.set_select_multiple(multiple)
    if folder and os.path.isdir(folder):
        fc.set_current_folder(folder)
    if save_name:
        fc.set_current_name(save_name)
        fc.set_do_overwrite_confirmation(True)
    for f in filters:
        ff = Gtk.FileFilter()
        if f == 'audio':
            ff.set_name('All supported files')
            for e in sorted(AUDIO_EXT | PLAYLIST_EXT):
                ff.add_pattern('*.' + e)
                ff.add_pattern('*.' + e.upper())
        elif f == 'playlist':
            ff.set_name('Playlists (*.m3u, *.m3u8, *.pls)')
            for e in PLAYLIST_EXT:
                ff.add_pattern('*.' + e)
                ff.add_pattern('*.' + e.upper())
        elif f == 'eqf':
            ff.set_name('EQ preset files (*.eqf)')
            ff.add_pattern('*.eqf')
            ff.add_pattern('*.EQF')
        elif f == 'html':
            ff.set_name('HTML (*.html)')
            ff.add_pattern('*.html')
        elif f == 'all':
            ff.set_name('All files')
            ff.add_pattern('*')
        fc.add_filter(ff)
    res = fc.run()
    out = None
    if res == Gtk.ResponseType.ACCEPT:
        out = fc.get_filenames() if multiple else fc.get_filename()
    fc.destroy()
    return out


def jump_to_time(parent, duration):
    d, box = _dialog(parent, 'Jump to time')
    box.add(Gtk.Label(label='Track length: %s\nJump to (m:ss or seconds):' % fmt_time(duration), xalign=0))
    ent = Gtk.Entry(activates_default=True)
    box.add(ent)
    d.show_all()
    r = d.run()
    txt = ent.get_text().strip()
    d.destroy()
    if r != Gtk.ResponseType.OK or not txt:
        return None
    try:
        parts = [float(p) for p in txt.split(':')]
    except ValueError:
        return None
    sec = 0.0
    for p in parts:
        sec = sec * 60 + p
    return sec


class JumpToFile(Gtk.Dialog):
    """Search the playlist as you type; Enter plays, 'Enqueue' marks next."""

    def __init__(self, app):
        super().__init__(title='Jump to file', transient_for=app.win, modal=True)
        self.app = app
        self.set_default_size(460, 420)
        self.add_button('_Close', Gtk.ResponseType.CLOSE)
        self.add_button('_Play next', 2)
        self.add_button('_Jump', Gtk.ResponseType.OK)
        self.set_default_response(Gtk.ResponseType.OK)
        box = self.get_content_area()
        box.set_spacing(6)
        box.set_border_width(8)
        self.ent = Gtk.SearchEntry(activates_default=True)
        box.pack_start(self.ent, False, False, 0)
        self.store = Gtk.ListStore(int, str, str)
        self.filter = self.store.filter_new()
        self.filter.set_visible_func(self._visible)
        tv = Gtk.TreeView(model=self.filter, headers_visible=False)
        r = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END)
        c = Gtk.TreeViewColumn('', r, text=1)
        c.set_expand(True)
        tv.append_column(c)
        tv.append_column(Gtk.TreeViewColumn('', Gtk.CellRendererText(xalign=1), text=2))
        tv.connect('row-activated', lambda *a: self.response(Gtk.ResponseType.OK))
        self.tv = tv
        sw = Gtk.ScrolledWindow()
        sw.add(tv)
        box.pack_start(sw, True, True, 0)
        for i, e in enumerate(app.pl.items):
            self.store.append([i, '%d. %s' % (i + 1, e.display),
                               fmt_time(e.length) if e.length and e.length > 0 else ''])
        self.ent.connect('search-changed', self._changed)
        self.ent.connect('key-press-event', self._keys)
        self.show_all()
        self._changed()

    def _visible(self, model, it, data=None):
        q = self.ent.get_text().lower().split()
        if not q:
            return True
        s = model[it][1].lower()
        return all(w in s for w in q)

    def _changed(self, *a):
        self.filter.refilter()
        if len(self.filter):
            self.tv.set_cursor(Gtk.TreePath(0))

    def _keys(self, w, ev):
        if ev.keyval in (Gdk.KEY_Down, Gdk.KEY_Up, Gdk.KEY_Page_Down, Gdk.KEY_Page_Up):
            self.tv.grab_focus()
            return self.tv.event(ev)
        return False

    def pick(self):
        r = self.run()
        model, it = self.tv.get_selection().get_selected()
        idx = model[it][0] if it else None
        self.destroy()
        if idx is None or r not in (Gtk.ResponseType.OK, 2):
            return None, None
        return idx, ('play' if r == Gtk.ResponseType.OK else 'next')


def file_info(parent, entry, live_tags, engine_info):
    d, box = _dialog(parent, 'File info', (('_Close', Gtk.ResponseType.CLOSE),))
    grid = Gtk.Grid(column_spacing=12, row_spacing=4)
    i = entry.info
    rows = [
        ('Location', entry.path or entry.uri),
        ('Title', live_tags.get('title') or entry.title or ''),
        ('Artist', live_tags.get('artist') or entry.artist or ''),
        ('Album', entry.album or i.get('album', '')),
        ('Album artist', i.get('album-artist', '')),
        ('Track', str(i.get('track-number', '')) if i.get('track-number') else ''),
        ('Year', str(i.get('year', '')) if i.get('year') else ''),
        ('Genre', live_tags.get('genre') or i.get('genre', '')),
        ('Comment', i.get('comment', '')),
        ('Length', fmt_time(entry.length) if entry.length and entry.length > 0 else 'unknown'),
        ('Codec', live_tags.get('audio-codec') or i.get('audio-codec', '')),
        ('Container', i.get('container-format', '')),
        ('Bitrate', ('%d kbps' % round(i['bitrate'] / 1000.0)) if i.get('bitrate') else engine_info.get('bitrate', '')),
        ('Sample rate', ('%d Hz' % i['rate']) if i.get('rate') else engine_info.get('rate', '')),
        ('Channels', str(i.get('channels', '')) if i.get('channels') else ''),
        ('Bit depth', str(i.get('depth', '')) if i.get('depth') else ''),
    ]
    if entry.path and os.path.exists(entry.path):
        rows.append(('File size', '%.2f MB' % (os.path.getsize(entry.path) / 1048576.0)))
    r = 0
    for k, v in rows:
        if not v:
            continue
        lk = Gtk.Label(label=k + ':', xalign=1)
        lk.get_style_context().add_class('dim-label')
        lv = Gtk.Label(label=v, xalign=0, selectable=True, wrap=True, max_width_chars=60)
        grid.attach(lk, 0, r, 1, 1)
        grid.attach(lv, 1, r, 1, 1)
        r += 1
    box.add(grid)
    d.show_all()
    d.run()
    d.destroy()


def bookmarks_editor(parent, bookmarks):
    """Edit the bookmark list in place. Returns the new list."""
    d, box = _dialog(parent, 'Edit bookmarks', (('_Close', Gtk.ResponseType.CLOSE),))
    store = Gtk.ListStore(str, str)
    for b in bookmarks:
        store.append([b['title'], b['uri']])
    tv = Gtk.TreeView(model=store)
    cell = Gtk.CellRendererText(editable=True)

    def edited(c, path, text):
        store[path][0] = text
    cell.connect('edited', edited)
    tv.append_column(Gtk.TreeViewColumn('Title', cell, text=0))
    tv.append_column(Gtk.TreeViewColumn('Location', Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.MIDDLE), text=1))
    sw = Gtk.ScrolledWindow(min_content_height=240, min_content_width=520)
    sw.add(tv)
    box.pack_start(sw, True, True, 0)
    hb = Gtk.Box(spacing=6)
    rm = Gtk.Button(label='Remove')

    def remove(*a):
        model, it = tv.get_selection().get_selected()
        if it:
            model.remove(it)
    rm.connect('clicked', remove)
    hb.pack_start(rm, False, False, 0)
    box.add(hb)
    d.show_all()
    d.run()
    out = [{'title': row[0], 'uri': row[1]} for row in store]
    d.destroy()
    return out


def preferences(app):
    cfg = app.cfg
    d, box = _dialog(app.win, 'Preferences', (('_Close', Gtk.ResponseType.CLOSE),))
    grid = Gtk.Grid(column_spacing=12, row_spacing=8)
    row = [0]

    def add(label, widget):
        grid.attach(Gtk.Label(label=label, xalign=1), 0, row[0], 1, 1)
        grid.attach(widget, 1, row[0], 1, 1)
        row[0] += 1

    theme = Gtk.ComboBoxText()
    from .theme import THEMES
    for i, n in enumerate(THEMES):
        theme.append_text(n)
        if n == cfg['theme']:
            theme.set_active(i)
    theme.connect('changed', lambda w: app.set_theme(w.get_active_text()))
    add('Theme', theme)
    zoom = Gtk.ComboBoxText()
    for z in app.ZOOMS:
        zoom.append(str(z), '%d%%' % round(z * 100))
    zoom.set_active_id(str(min(app.ZOOMS, key=lambda z: abs(z - app.scale))))
    zoom.connect('changed', lambda w: app.set_scale(float(w.get_active_id())))
    add('Size (zoom)', zoom)

    def check(label, key, cb=None):
        c = Gtk.CheckButton(label=label, active=bool(cfg[key]))

        def toggled(w):
            if cb:
                cb(w.get_active())
            else:
                cfg[key] = w.get_active()
                app.redraw()
        c.connect('toggled', toggled)
        grid.attach(c, 1, row[0], 1, 1)
        row[0] += 1

    check('Always on top', 'always_on_top', lambda v: app.set_on_top(v))
    check('Scroll song title', 'autoscroll')
    check('Show numbers in playlist', 'pl_numbers')
    check('Manual playlist advance (stop after each track)', 'manual_advance')
    check('Resume last track on startup', 'resume')
    fade = Gtk.SpinButton.new_with_range(0.2, 10.0, 0.1)
    fade.set_value(cfg['fade_seconds'])
    fade.connect('value-changed', lambda w: cfg.__setitem__('fade_seconds', w.get_value()))
    add('Fade-out length (s)', fade)
    vis = Gtk.ComboBoxText()
    for i, m in enumerate(('spectrum', 'scope', 'off')):
        vis.append(m, {'spectrum': 'Spectrum analyser', 'scope': 'Oscilloscope', 'off': 'Off'}[m])
    vis.set_active_id(cfg['vis_mode'])
    vis.connect('changed', lambda w: (cfg.__setitem__('vis_mode', w.get_active_id()), app.redraw()))
    add('Visualization', vis)
    box.add(grid)
    d.show_all()
    d.run()
    d.destroy()
