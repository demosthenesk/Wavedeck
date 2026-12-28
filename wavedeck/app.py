"""Application controller: window, actions, menus, keyboard, persistence."""
import os
import sys
import time

import gi
gi.require_version('Gtk', '3.0')
gi.require_version('Gdk', '3.0')
from gi.repository import Gtk, Gdk, GLib, Gio

from . import __version__
from . import dialogs as D
from . import presets as P
from .config import Config, PLAYLIST as PLAYLIST_FILE
from .engine import Engine
from .playlist import Playlist, save_playlist, load_playlist, html_playlist, fmt_time, to_uri
from .theme import Theme, THEMES
from .ui_main import MainPanel
from .ui_eq import EqPanel
from .ui_playlist import PlaylistPanel
from . import milkdrop as MD
from . import milkdrop3 as MD3

APP_ID = 'io.github.wavedeck.Wavedeck'
HERE = os.path.dirname(os.path.abspath(__file__))


class WavedeckApp(Gtk.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID, flags=Gio.ApplicationFlags.HANDLES_COMMAND_LINE)
        self.win = None

    # ================================================================ lifecycle
    def do_startup(self):
        Gtk.Application.do_startup(self)
        self.cfg = Config()
        self.theme = Theme(self.cfg['theme'])
        try:
            z = float(self.cfg.get('zoom', 1.5))
        except (TypeError, ValueError):
            z = 1.5
        self.scale = min(3.0, max(1.0, z))
        self.engine = Engine()
        self.pl = Playlist()
        self.pl.shuffle = self.cfg['shuffle']
        self.focus_panel = None
        self._feedback = None
        self._feedback_until = 0
        self.pending_entry = None
        self.stop_after_current = False
        self.error_streak = 0
        self._menu = None
        self._ticks = 0
        self.milkdrop = None
        self.milkdrop3 = None
        self._build_window()
        self.engine.connect('state', self._on_state)
        self.engine.connect('track-started', self._on_track_started)
        self.engine.connect('eos', self._on_eos)
        self.engine.connect('error', self._on_error)
        self.engine.connect('tags', lambda e, t: self.redraw())
        self.engine.connect('buffering', self._on_buffering)
        self.engine.next_uri_cb = self._gapless_next
        self.engine.set_volume(self.cfg['volume'])
        self.engine.set_balance(self.cfg['balance'])
        self.apply_eq()
        self.pl.connect(self._on_pl_changed)
        self._load_session()
        GLib.timeout_add(33, self._tick)
        try:
            from .mpris import Mpris
            self.mpris = Mpris(self)
        except Exception as ex:   # D-Bus not available: keep going
            print('MPRIS disabled:', ex, file=sys.stderr)
            self.mpris = None

    def do_command_line(self, cl):
        args = cl.get_arguments()[1:]
        enqueue = '--enqueue' in args or '-e' in args
        files = []
        for a in args:
            if a in ('--enqueue', '-e'):
                continue
            if a in ('--play-pause', '--next', '--prev', '--stop'):
                {'--play-pause': self.pause_toggle_or_play, '--next': self.next_track,
                 '--prev': self.prev_track, '--stop': self.stop}[a]()
                continue
            if a == '--milkdrop':
                if not self.milkdrop:
                    GLib.idle_add(lambda: (self.toggle_milkdrop(), False)[1])
                continue
            if a == '--milkdrop3':
                if not self.milkdrop3:
                    GLib.idle_add(lambda: (self.toggle_milkdrop3(), False)[1])
                continue
            if a.startswith('-'):
                continue
            files.append(cl.create_file_for_arg(a).get_uri())
        if files:
            self.open_paths(files, replace=not enqueue)
        self.activate()
        return 0

    def do_activate(self):
        self.win.present()

    def _build_window(self):
        w = Gtk.ApplicationWindow(application=self, title='Wavedeck')
        w.set_decorated(False)
        w.set_resizable(False)
        w.set_app_paintable(True)
        icon = os.path.join(HERE, 'data', 'wavedeck.svg')
        if os.path.exists(icon):
            try:
                w.set_icon_from_file(icon)
            except GLib.Error:
                pass
        w.set_icon_name('wavedeck')
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.main = MainPanel(self)
        self.eqp = EqPanel(self)
        self.plp = PlaylistPanel(self)
        for p in (self.main, self.eqp, self.plp):
            box.pack_start(p, False, False, 0)
            p.drag_dest_set(Gtk.DestDefaults.ALL, [], Gdk.DragAction.COPY)
            p.drag_dest_add_uri_targets()
            p.connect('drag-data-received', self._on_drop)
        w.add(box)
        w.connect('key-press-event', self._on_key)
        w.connect('delete-event', lambda *a: (self.quit_app(), True)[1])
        self.win = w
        box.show_all()
        self.eqp.set_visible(self.cfg['show_eq'])
        self.plp.set_visible(self.cfg['show_pl'])
        if self.cfg['always_on_top']:
            w.set_keep_above(True)
        pos = self.cfg.get('pos')
        if pos and self._is_x11():
            w.move(int(pos[0]), int(pos[1]))
        self.focus_panel = self.main
        self._build_keys()

    def _is_x11(self):
        try:
            gi.require_version('GdkX11', '3.0')
            from gi.repository import GdkX11
            return isinstance(Gdk.Display.get_default(), GdkX11.X11Display)
        except (ValueError, ImportError):
            return False

    def _load_session(self):
        if os.path.exists(PLAYLIST_FILE):
            ents = load_playlist(PLAYLIST_FILE)
            self.pl.insert_entries(ents)
            idx = self.cfg['current_index']
            if 0 <= idx < len(ents):
                self.pl.current = ents[idx]
                self.plp.ensure_visible(idx)
                if self.cfg['resume'] and self.cfg['resume_pos'] > 1 and not ents[idx].is_stream:
                    self._resume_to = self.cfg['resume_pos']
        self.pl.reshuffle()

    def save_session(self):
        try:
            if self.win and self._is_x11():
                self.cfg['pos'] = list(self.win.get_position())
            self.cfg['current_index'] = self.pl.index(self.pl.current) if self.pl.current else -1
            self.cfg['resume_pos'] = self.engine.position() if self.engine.state != 'stopped' else 0.0
            self.cfg.save()
            save_playlist(PLAYLIST_FILE, self.pl.items)
        except OSError as ex:
            print('Could not save session:', ex, file=sys.stderr)

    def quit_app(self):
        if self.milkdrop:
            self.milkdrop.destroy()
            self.milkdrop = None
        if self.milkdrop3:
            self.milkdrop3.destroy()
            self.milkdrop3 = None
        self.save_session()
        self.engine.stop()
        self.quit()

    # ================================================================ helpers
    def redraw(self):
        for p in (self.main, self.eqp, self.plp):
            p.queue_draw()

    def relayout(self):
        for p in (self.main, self.eqp, self.plp):
            p.update_size()
        self.win.resize(1, 1)
        self.redraw()

    def begin_move(self, ev):
        self.win.begin_move_drag(ev.button, int(ev.x_root), int(ev.y_root), ev.time)

    def minimize(self):
        self.win.iconify()

    def set_feedback(self, text, seconds=None):
        self._feedback = text
        self._feedback_until = time.time() + seconds if seconds else 0
        self.main.queue_draw()

    def clear_feedback(self):
        self._feedback = None
        self.main.queue_draw()

    def feedback_text(self):
        if self._feedback and self._feedback_until and time.time() > self._feedback_until:
            self._feedback = None
        return self._feedback

    def marquee_text(self):
        e = self.pl.current
        if not e:
            return 'WAVEDECK %s' % __version__
        t = self.engine.tags if self.engine.uri == e.uri else {}
        if e.is_stream:
            name = t.get('title') or e.title or e.uri
            if t.get('organization'):
                name = '%s (%s)' % (name, t['organization'])
        else:
            name = e.display
        idx = self.pl.index(e) + 1
        s = '%d. %s' % (idx, name)
        if e.length and e.length > 0:
            s += ' (%s)' % fmt_time(e.length)
        return s

    def stream_info(self):
        en = self.engine
        if en.state == 'stopped':
            return '', '', 0
        br = en.tags.get('bitrate') or en.tags.get('nominal-bitrate')
        e = self.pl.current
        if not br and e:
            br = e.info.get('bitrate')
        kbps = str(int(round(br / 1000.0))) if br else ''
        khz = str(int(round(en.rate / 1000.0))) if en.rate else ''
        ch = en.channels or (e.info.get('channels', 0) if e else 0)
        return kbps, khz, ch

    def _tick(self):
        self._ticks += 1
        self.main.tick()
        if self._ticks % 15 == 0:
            e = self.pl.current
            if e and self.engine.state != 'stopped' and (not e.length or e.length <= 0):
                d = self.engine.duration()
                if d > 0:
                    e.length = d
                    self.plp.queue_draw()
            if self.plp.get_visible():
                self.plp.queue_draw()
        return True

    def _on_pl_changed(self):
        self.plp.clamp_top()
        self.plp.queue_draw()
        self.main.queue_draw()

    # ================================================================ transport
    def play_entry(self, e, start_at=0.0):
        if e is None:
            return
        self.pl.current = e
        self.pending_entry = None
        self.engine.load(e.uri)
        self.engine.play()
        if start_at > 0:
            def later():
                if self.engine.state == 'playing':
                    self.engine.seek(start_at)
                    return False
                return self.engine.uri == e.uri
            GLib.timeout_add(120, later)
        self._track_changed()

    def _track_changed(self):
        e = self.pl.current
        if e is not None:
            self.plp.ensure_visible(max(0, self.pl.index(e)))
            if self.cfg['eq_auto']:
                self._auto_load_preset(e)
        self.main.marquee_off = 0
        if self.mpris:
            self.mpris.new_track()
        if self.milkdrop and e is not None:
            self.milkdrop.track_changed(self.marquee_text())
        if self.milkdrop3 and e is not None:
            self.milkdrop3.track_changed(self.marquee_text())
        self.redraw()

    # ================================================================ MilkDrop
    def toggle_milkdrop(self):
        if self.milkdrop:
            w, self.milkdrop = self.milkdrop, None
            w.destroy()
            self.engine.pcm_sink = None
            return
        if not MD.available():
            self.error_box('MilkDrop is unavailable', MD.library_error() or 'libprojectM-4 could not be loaded.')
            return
        if self.milkdrop3:              # both viewers listen to the same audio tap
            self.toggle_milkdrop3()
        self.milkdrop = MD.MilkDropWindow(self)

    def toggle_milkdrop3(self):
        """The MilkDrop 3 engine preview (libmilkdrop3), independent of the MilkDrop 2 viewer."""
        if self.milkdrop3:
            w, self.milkdrop3 = self.milkdrop3, None
            w.destroy()
            self.engine.pcm_sink = None
            return
        if not MD3.available():
            self.error_box('MilkDrop 3 is unavailable', MD3.library_error() or 'libmilkdrop3 could not be loaded.')
            return
        if self.milkdrop:
            self.toggle_milkdrop()
        self.milkdrop3 = MD3.MilkDrop3Window(self)

    def milkdrop_settings(self):
        changed, folder_changed = MD.settings_dialog(self)
        if changed and self.milkdrop:
            self.milkdrop.settings_changed(folder_changed)

    def milkdrop3_settings(self):
        changed, folders_changed = MD3.settings_dialog(self)
        if changed and self.milkdrop3:
            self.milkdrop3.settings_changed(folders_changed)

    def milkdrop3_choose(self):
        if not self.milkdrop3:
            self.toggle_milkdrop3()
        if self.milkdrop3:
            self.milkdrop3.choose_dialog()

    def milkdrop_choose(self):
        if not self.milkdrop:
            self.toggle_milkdrop()
        md = self.milkdrop
        if not md:
            return
        if not md.presets:
            self.set_feedback('MILKDROP: NO PRESETS LOADED YET', 2)
            return
        path = MD.ChoosePresetDialog(md, md.presets, md.folder,
                                     md.presets[md.index] if md.index >= 0 else None).pick()
        if path:
            md.choose(path)

    def _milkdrop_do(self, name):
        md = self.milkdrop
        if md:
            {'next': lambda: md.next(True), 'hard': lambda: md.next(False), 'prev': md.previous,
             'random': md.toggle_random, 'lock': md.toggle_lock, 'full': md.toggle_fullscreen}[name]()

    def _milkdrop_duration(self, v):
        self.cfg['milkdrop_duration'] = v
        if self.milkdrop:
            self.milkdrop.apply_settings()

    def _milkdrop_spec(self):
        c = self.cfg
        return [('_Next preset', 'N / Space', lambda: self._milkdrop_do('next')),
                ('Next preset (_hard cut)', 'H', lambda: self._milkdrop_do('hard')),
                ('_Previous preset', 'P', lambda: self._milkdrop_do('prev')),
                ('_Choose preset...', 'Ctrl+K', self.milkdrop_choose),
                None,
                ('_Random order', 'R', lambda: self._milkdrop_do('random'), c.get('milkdrop_random', True)),
                ('_Lock current preset', 'L', lambda: self._milkdrop_do('lock'), c.get('milkdrop_locked', False)),
                ('Change preset _every', [('%s' % ('never' if v == 0 else '%d seconds' % v), None,
                                          (lambda v=v: self._milkdrop_duration(v)),
                                          int(c.get('milkdrop_duration', 20)) == v) for v in MD.DURATIONS]),
                None,
                ('_Fullscreen', 'F', lambda: self._milkdrop_do('full')),
                ('_Settings...', 'Alt+K', self.milkdrop_settings),
                ('<< _Get more presets! >>', None, lambda: self._launch(MD.PRESET_COLLECTION_URL)),
                None,
                ('_Close MilkDrop', 'Ctrl+Shift+K', self.toggle_milkdrop)]

    def play(self):
        st = self.engine.state
        if st == 'paused':
            self.engine.play()
            return
        if st == 'playing' and self.pl.current:
            self.engine.seek(0)
            return
        e = self.pl.current
        if e is None:
            sel = self.pl.selected()
            e = sel[0] if sel else (self.pl.items[0] if self.pl.items else None)
        if e is None:
            self.open_files(replace=True)
            return
        start = 0.0
        if getattr(self, '_resume_to', None) and e is self.pl.current:
            start = self._resume_to
        self._resume_to = None
        self.play_entry(e, start)

    def play_clicked(self, m):
        if m['shift']:
            self.open_files(replace=True)
        elif m['ctrl']:
            self.open_url(replace=True)
        else:
            self.play()

    def pause_toggle(self):
        st = self.engine.state
        if st == 'playing':
            self.engine.pause()
        elif st == 'paused':
            self.engine.play()

    def pause_toggle_or_play(self):
        if self.engine.state == 'stopped':
            self.play()
        else:
            self.pause_toggle()

    def stop(self):
        self.engine.stop()
        self.stop_after_current = False

    def stop_clicked(self, m):
        if m['shift']:
            self.engine.fade_stop(self.cfg['fade_seconds'])
        elif m['ctrl']:
            self.toggle_stop_after_current()
        else:
            self.stop()

    def toggle_stop_after_current(self):
        self.stop_after_current = not self.stop_after_current
        self.set_feedback('STOP AFTER CURRENT: %s' % ('ON' if self.stop_after_current else 'OFF'), 1.5)

    def _goto(self, e):
        if e is None:
            return
        if self.engine.state == 'stopped':
            self.pl.current = e
            self._resume_to = None
            self._track_changed()
        else:
            self.play_entry(e)

    def next_track(self):
        self._goto(self.pl.neighbour(1, wrap=True))

    def prev_track(self):
        self._goto(self.pl.neighbour(-1, wrap=True))

    def next_clicked(self, m):
        if m['ctrl']:
            self.end_of_list()
        elif m['shift']:
            self.seek_rel(5)
        else:
            self.next_track()

    def prev_clicked(self, m):
        if m['ctrl']:
            self.start_of_list()
        elif m['shift']:
            self.seek_rel(-5)
        else:
            self.prev_track()

    def start_of_list(self):
        if self.pl.items:
            self._goto(self.pl.items[0])

    def end_of_list(self):
        if self.pl.items:
            self._goto(self.pl.items[-1])

    def skip_tracks(self, n):
        if not self.pl.items:
            return
        i = self.pl.index(self.pl.current) if self.pl.current else 0
        self._goto(self.pl.items[max(0, min(len(self.pl.items) - 1, i + n))])

    def seek_rel(self, sec):
        if self.engine.state != 'stopped':
            self.engine.seek(self.engine.position() + sec)

    def eject_clicked(self, m):
        if m['shift']:
            self.open_folder(replace=True)
        elif m['ctrl']:
            self.open_url(replace=True)
        else:
            self.open_files(replace=True)

    # ================================================================ opening
    def open_paths(self, paths, replace=True, at=None):
        if replace:
            self.engine.stop()
            self.pl.clear()
        new = self.pl.add(paths, at=at)
        if new and replace:
            self.play_entry(new[0])
        return new

    def _last_dir(self):
        return self.cfg.get('last_dir') or GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_MUSIC) \
            or os.path.expanduser('~')

    def open_files(self, replace=True):
        files = D.file_chooser(self.win, 'Play file(s)' if replace else 'Add file(s)', Gtk.FileChooserAction.OPEN,
                               multiple=True, filters=('audio', 'playlist', 'all'), folder=self._last_dir())
        if files:
            self.cfg['last_dir'] = os.path.dirname(files[0])
            self.open_paths(files, replace=replace)

    def open_folder(self, replace=True):
        d = D.file_chooser(self.win, 'Play folder' if replace else 'Add folder', Gtk.FileChooserAction.SELECT_FOLDER,
                           filters=(), folder=self._last_dir())
        if d:
            self.cfg['last_dir'] = d
            self.open_paths([d], replace=replace)

    def open_url(self, replace=True):
        u = D.prompt(self.win, 'Open URL', 'Enter a URL or path (http stream, file, playlist):')
        if u:
            self.open_paths([u], replace=replace)

    def _on_drop(self, widget, ctx, x, y, data, info, t):
        uris = data.get_uris() or []
        if not uris:
            return
        if widget is self.plp:
            r = self.plp.row_at(x / self.scale, y / self.scale)
            at = None if r is None or r < 0 else r
            self.open_paths(uris, replace=False, at=at)
        else:
            self.open_paths(uris, replace=True)

    # ================================================================ audio settings
    def set_volume(self, v):
        self.cfg['volume'] = max(0.0, min(1.0, v))
        self.engine.set_volume(self.cfg['volume'])
        self.main.queue_draw()
        if self.mpris:
            self.mpris.changed('Volume')

    def change_volume(self, d):
        self.set_volume(self.cfg['volume'] + d)
        self.set_feedback('VOLUME: %d%%' % round(self.cfg['volume'] * 100), 1.0)

    def set_balance(self, b):
        self.cfg['balance'] = 0.0 if abs(b) < 0.02 else max(-1.0, min(1.0, b))
        self.engine.set_balance(self.cfg['balance'])

    def toggle_shuffle(self):
        self.cfg['shuffle'] = not self.cfg['shuffle']
        self.pl.set_shuffle(self.cfg['shuffle'])
        self.main.queue_draw()
        if self.mpris:
            self.mpris.changed('Shuffle')

    def toggle_repeat(self):
        self.cfg['repeat'] = not self.cfg['repeat']
        self.main.queue_draw()
        if self.mpris:
            self.mpris.changed('LoopStatus')

    def toggle_manual_advance(self):
        self.cfg['manual_advance'] = not self.cfg['manual_advance']
        self.set_feedback('MANUAL ADVANCE: %s' % ('ON' if self.cfg['manual_advance'] else 'OFF'), 1.5)

    def toggle_time_mode(self):
        self.cfg['time_remaining'] = not self.cfg['time_remaining']
        self.main.queue_draw()

    def cycle_vis(self):
        order = ['spectrum', 'scope', 'off']
        self.cfg['vis_mode'] = order[(order.index(self.cfg['vis_mode']) + 1) % 3] \
            if self.cfg['vis_mode'] in order else 'spectrum'

    # ================================================================ windows
    def toggle_eq_panel(self):
        self.cfg['show_eq'] = not self.cfg['show_eq']
        self.eqp.set_visible(self.cfg['show_eq'])
        self.relayout()

    def toggle_pl_panel(self):
        self.cfg['show_pl'] = not self.cfg['show_pl']
        self.plp.set_visible(self.cfg['show_pl'])
        self.relayout()

    def toggle_shade(self):
        self.cfg['shade'] = not self.cfg['shade']
        self.main.set_shade(self.cfg['shade'])
        self.relayout()

    ZOOMS = (1.0, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0)

    def set_scale(self, s):
        s = round(min(3.0, max(1.0, float(s))), 2)
        if s != 2.0:
            self.cfg['last_zoom'] = s
        self.scale = s
        self.cfg['zoom'] = s
        self.relayout()
        self.set_feedback('ZOOM: %d%%' % round(s * 100), 1.2)

    def toggle_double(self):
        self.set_scale(self.cfg.get('last_zoom', 1.5) if self.scale == 2.0 else 2.0)

    def zoom_step(self, d):
        zs = self.ZOOMS
        cur = min(range(len(zs)), key=lambda i: abs(zs[i] - self.scale))
        self.set_scale(zs[max(0, min(len(zs) - 1, cur + d))])

    def set_on_top(self, v):
        self.cfg['always_on_top'] = v
        self.win.set_keep_above(v)

    def set_theme(self, name):
        if name in THEMES:
            self.cfg['theme'] = name
            self.theme.set(name)
            self.redraw()

    # ================================================================ equalizer
    def apply_eq(self):
        self.engine.set_eq(self.cfg['eq_enabled'], self.cfg['eq_preamp'], self.cfg['eq_gains'])
        self.eqp.queue_draw()

    def set_band(self, i, db):
        self.cfg['eq_gains'][i] = round(max(-12.0, min(12.0, db)), 1)
        self.apply_eq()

    def set_preamp(self, db):
        self.cfg['eq_preamp'] = round(max(-12.0, min(12.0, db)), 1)
        self.apply_eq()

    def set_all_bands(self, db):
        self.cfg['eq_gains'] = [float(db)] * 10
        self.apply_eq()

    def toggle_eq_enabled(self):
        self.cfg['eq_enabled'] = not self.cfg['eq_enabled']
        self.apply_eq()

    def toggle_eq_auto(self):
        self.cfg['eq_auto'] = not self.cfg['eq_auto']
        self.eqp.queue_draw()

    def _set_preset(self, pre, gains):
        self.cfg['eq_preamp'] = float(pre)
        self.cfg['eq_gains'] = [float(g) for g in gains][:10]
        self.apply_eq()

    def all_presets(self):
        out = dict(P.BUILTIN)
        out.update({k: tuple(v) for k, v in self.cfg['user_presets'].items()})
        return out

    def load_preset(self, name):
        p = self.all_presets().get(name)
        if p:
            self._set_preset(p[0], p[1])
            self.set_feedback('EQ PRESET: %s' % name.upper(), 1.5)

    def _current_preset(self):
        return [self.cfg['eq_preamp'], list(self.cfg['eq_gains'])]

    def save_preset_dialog(self):
        name = D.prompt(self.win, 'Save EQ preset', 'Preset name:')
        if name:
            self.cfg['user_presets'][name] = self._current_preset()

    def delete_preset_dialog(self):
        names = sorted(self.cfg['user_presets'])
        if not names:
            self.set_feedback('NO USER PRESETS', 1.5)
            return
        n = D.choose(self.win, 'Delete preset', names)
        if n:
            self.cfg['user_presets'].pop(n, None)

    def _auto_key(self, e):
        return e.filename.lower()

    def save_auto_preset(self):
        e = self.pl.current
        if e:
            self.cfg['auto_presets'][self._auto_key(e)] = self._current_preset()
            self.set_feedback('AUTO PRESET SAVED', 1.5)

    def delete_auto_preset(self):
        e = self.pl.current
        if e and self.cfg['auto_presets'].pop(self._auto_key(e), None) is not None:
            self.set_feedback('AUTO PRESET DELETED', 1.5)

    def load_auto_preset(self):
        e = self.pl.current
        if e and not self._auto_load_preset(e):
            self.set_feedback('NO AUTO PRESET FOR THIS FILE', 1.5)

    def _auto_load_preset(self, e):
        p = self.cfg['auto_presets'].get(self._auto_key(e))
        if p:
            self._set_preset(p[0], p[1])
            return True
        if self.cfg.get('default_preset'):
            p = self.cfg['default_preset']
            self._set_preset(p[0], p[1])
        return False

    def save_default_preset(self):
        self.cfg['default_preset'] = self._current_preset()
        self.set_feedback('DEFAULT PRESET SAVED', 1.5)

    def load_default_preset(self):
        p = self.cfg.get('default_preset')
        if p:
            self._set_preset(p[0], p[1])
        else:
            self.load_preset('Flat')

    def import_eqf(self):
        f = D.file_chooser(self.win, 'Load EQ preset file', Gtk.FileChooserAction.OPEN, filters=('eqf', 'all'))
        if not f:
            return
        try:
            items = P.read_eqf(f)
        except (OSError, ValueError) as ex:
            self.error_box('Could not read preset file', str(ex))
            return
        for name, pre, gains in items:
            self.cfg['user_presets'][name] = [pre, gains]
        name, pre, gains = items[0]
        self._set_preset(pre, gains)
        self.set_feedback('LOADED %d PRESET(S)' % len(items), 1.5)

    def export_eqf(self):
        f = D.file_chooser(self.win, 'Save EQ preset file', Gtk.FileChooserAction.SAVE, filters=('eqf',),
                           save_name='preset.eqf')
        if not f:
            return
        if not f.lower().endswith('.eqf'):
            f += '.eqf'
        name = os.path.splitext(os.path.basename(f))[0]
        try:
            P.write_eqf(f, [(name, self.cfg['eq_preamp'], self.cfg['eq_gains'])])
        except OSError as ex:
            self.error_box('Could not save preset file', str(ex))

    # ================================================================ playlist ops
    def play_entry_selected(self):
        sel = self.pl.selected()
        if sel:
            self.play_entry(sel[0])

    def play_next_after_current(self, e):
        """Move an entry right after the current one."""
        if e is self.pl.current:
            return
        self.pl.items.remove(e)
        i = self.pl.index(self.pl.current) + 1 if self.pl.current else 0
        self.pl.items.insert(i, e)
        if self.pl.shuffle and self.pl.current in self.pl._order:
            self.pl._order.remove(e)
            self.pl._order.insert(self.pl._order.index(self.pl.current) + 1, e)
        self.pl.changed()

    def jump_to_file(self):
        if not self.pl.items:
            return
        idx, how = D.JumpToFile(self).pick()
        if idx is None:
            return
        e = self.pl.items[idx]
        if how == 'play':
            self.play_entry(e)
        else:
            self.play_next_after_current(e)

    def jump_to_time(self):
        if self.engine.state == 'stopped':
            return
        s = D.jump_to_time(self.win, self.engine.duration())
        if s is not None:
            self.engine.seek(s)

    def file_info(self, entry=None):
        if entry is None:
            if self.focus_panel is self.plp and self.pl.selected():
                entry = self.pl.selected()[0]
            else:
                entry = self.pl.current
        if entry is None:
            return
        if not entry.scanned and not entry.is_stream:
            self.pl.scanner.queue([entry])
        tags = self.engine.tags if self.engine.uri == entry.uri else {}
        info = {}
        if self.engine.uri == entry.uri and self.engine.rate:
            info['rate'] = '%d Hz' % self.engine.rate
        D.file_info(self.win, entry, tags, info)

    def remove_selected(self):
        self.pl.remove_selected()

    def crop_selected(self):
        self.pl.crop_selected()

    def clear_playlist(self):
        self.pl.clear()

    def remove_missing(self):
        n = self.pl.remove_missing()
        self.set_feedback('REMOVED %d MISSING FILE(S)' % n, 2)

    def trash_selected(self):
        sel = [e for e in self.pl.selected() if e.path]
        if not sel:
            return
        dlg = Gtk.MessageDialog(transient_for=self.win, modal=True, message_type=Gtk.MessageType.WARNING,
                                buttons=Gtk.ButtonsType.OK_CANCEL,
                                text='Move %d file(s) to the Trash?' % len(sel))
        dlg.format_secondary_text('\n'.join(e.filename for e in sel[:10]) + ('\n...' if len(sel) > 10 else ''))
        r = dlg.run()
        dlg.destroy()
        if r != Gtk.ResponseType.OK:
            return
        done = []
        for e in sel:
            if e is self.pl.current:
                self.engine.stop()
            try:
                Gio.File.new_for_uri(e.uri).trash(None)
                done.append(e)
            except GLib.Error as ex:
                self.error_box('Could not move to Trash', '%s\n%s' % (e.filename, ex.message))
        self.pl.remove(done)

    def explore_folder(self):
        sel = self.pl.selected() or ([self.pl.current] if self.pl.current else [])
        dirs = []
        for e in sel:
            if e and e.path:
                d = os.path.dirname(e.path)
                if d not in dirs:
                    dirs.append(d)
        for d in dirs[:5]:
            self._launch(to_uri(d))

    def new_playlist(self):
        self.engine.stop()
        self.pl.clear()

    def open_playlist(self):
        f = D.file_chooser(self.win, 'Open playlist', Gtk.FileChooserAction.OPEN, filters=('playlist', 'all'),
                           folder=self._last_dir())
        if f:
            self.engine.stop()
            self.pl.clear()
            self.pl.insert_entries(load_playlist(f))

    def save_playlist_dialog(self):
        f = D.file_chooser(self.win, 'Save playlist', Gtk.FileChooserAction.SAVE, filters=('playlist',),
                           save_name='playlist.m3u8', folder=self._last_dir())
        if f:
            if os.path.splitext(f)[1].lower() not in ('.m3u', '.m3u8', '.pls'):
                f += '.m3u8'
            try:
                save_playlist(f, self.pl.items)
            except OSError as ex:
                self.error_box('Could not save playlist', str(ex))

    def html_export(self):
        path = os.path.join(GLib.get_user_cache_dir(), 'wavedeck-playlist.html')
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8') as f:
            f.write(html_playlist(self.pl.items, 'Wavedeck'))
        self._launch(to_uri(path))

    def _launch(self, uri):
        try:
            Gio.AppInfo.launch_default_for_uri(uri, None)
        except GLib.Error as ex:
            self.set_feedback('CANNOT OPEN: %s' % ex.message.upper(), 3)

    def rescan_selected(self):
        sel = self.pl.selected()
        for e in sel:
            e.scanned = False
        self.pl.scanner.queue(sel, force=True)

    def select_all(self):
        self.pl.select_all(True)

    # ================================================================ bookmarks
    def add_bookmark(self, entries=None):
        entries = entries or ([self.pl.current] if self.pl.current else [])
        for e in entries:
            self.cfg['bookmarks'].append({'title': e.display, 'uri': e.uri})
        if entries:
            self.set_feedback('BOOKMARK ADDED', 1.2)

    def edit_bookmarks(self):
        self.cfg['bookmarks'] = D.bookmarks_editor(self.win, self.cfg['bookmarks'])

    def play_bookmark(self, b):
        self.open_paths([b['uri']], replace=True)

    # ================================================================ misc dialogs
    def error_box(self, title, msg):
        d = Gtk.MessageDialog(transient_for=self.win, modal=True, message_type=Gtk.MessageType.ERROR,
                              buttons=Gtk.ButtonsType.CLOSE, text=title)
        d.format_secondary_text(msg)
        d.run()
        d.destroy()

    def preferences(self):
        D.preferences(self)

    def about(self):
        d = Gtk.AboutDialog(transient_for=self.win, modal=True)
        d.set_program_name('Wavedeck')
        d.set_version(__version__)
        d.set_comments('A compact, skinnable-feeling desktop audio player for Linux, '
                       'modelled on the classic three-panel player layout.\n'
                       'Not affiliated with or endorsed by the makers of any other player.')
        d.set_license_type(Gtk.License.MIT_X11)
        d.set_logo_icon_name('wavedeck')
        d.run()
        d.destroy()

    def shortcuts(self):
        rows = [(a, label) for a, label, _cb, _scope in self.keys if label]
        txt = '\n'.join('%-22s %s' % (Gtk.accelerator_get_label(*Gtk.accelerator_parse(a)) or a, l)
                        for a, l in rows)
        d = Gtk.Dialog(title='Keyboard shortcuts', transient_for=self.win, modal=True)
        d.add_button('_Close', Gtk.ResponseType.CLOSE)
        lab = Gtk.Label(xalign=0)
        lab.set_markup('<tt>%s</tt>' % GLib.markup_escape_text(txt))
        sw = Gtk.ScrolledWindow(min_content_height=460, min_content_width=440)
        sw.add(lab)
        d.get_content_area().pack_start(sw, True, True, 6)
        d.show_all()
        d.run()
        d.destroy()

    # ================================================================ engine events
    def _gapless_next(self):
        # streaming thread
        if self.stop_after_current or self.cfg['manual_advance']:
            return None
        n = self.pl.neighbour(1, wrap=self.cfg['repeat'])
        if n is None:
            return None
        self.pending_entry = n
        return n.uri

    def _on_track_started(self, eng):
        if self.pending_entry is not None:
            self.pl.current = self.pending_entry
            self.pending_entry = None
            eng.tags = {}
            self._track_changed()
        self.error_streak = 0

    def _on_eos(self, eng):
        if self.stop_after_current:
            self.stop_after_current = False
        self.pending_entry = None
        self.redraw()

    def _on_error(self, eng, msg):
        self.set_feedback('ERROR: %s' % msg.upper(), 3)
        e = self.pl.current
        if e:
            e.missing = bool(e.path and not os.path.exists(e.path))
        self.error_streak += 1
        if self.error_streak < max(1, len(self.pl.items)) and not self.cfg['manual_advance']:
            n = self.pl.neighbour(1, wrap=self.cfg['repeat'])
            if n is not None:
                GLib.timeout_add(400, lambda: (self.play_entry(n), False)[1])

    def _on_buffering(self, eng, pct):
        if pct < 100:
            self.set_feedback('BUFFERING: %d%%' % pct, 1.0)

    def _on_state(self, eng, st):
        if self.mpris:
            self.mpris.changed('PlaybackStatus', 'Metadata')
        self.redraw()

    # ================================================================ menus
    def _item(self, label, accel=None, cb=None, check=None, sensitive=True):
        it = Gtk.CheckMenuItem() if check is not None else Gtk.MenuItem()
        box = Gtk.Box(spacing=28)
        lab = Gtk.Label.new_with_mnemonic(label)
        lab.set_xalign(0)
        box.pack_start(lab, True, True, 0)
        if accel:
            al = Gtk.Label(label=accel)
            al.get_style_context().add_class('dim-label')
            box.pack_end(al, False, False, 0)
        it.add(box)
        if check is not None:
            it.set_active(bool(check))
        if cb:
            it.connect('activate', lambda w: GLib.idle_add(lambda: (cb(), False)[1]))
        it.set_sensitive(sensitive)
        return it

    def _menu_from(self, spec):
        m = Gtk.Menu()
        for s in spec:
            if s is None:
                m.append(Gtk.SeparatorMenuItem())
            elif isinstance(s, Gtk.MenuItem):
                m.append(s)
            elif len(s) == 2 and isinstance(s[1], list):
                it = Gtk.MenuItem.new_with_mnemonic(s[0])
                it.set_submenu(self._menu_from(s[1]))
                m.append(it)
            else:
                label, accel, cb = s[0], s[1], s[2]
                check = s[3] if len(s) > 3 else None
                m.append(self._item(label, accel, cb, check))
        return m

    def _bookmark_items(self):
        bm = self.cfg['bookmarks']
        if not bm:
            return [self._item('(no bookmarks)', sensitive=False)]
        return [(b['title'][:60], None, (lambda b=b: self.play_bookmark(b))) for b in bm[:40]]

    def _preset_spec(self):
        builtin = [(n, None, (lambda n=n: self.load_preset(n))) for n in P.BUILTIN]
        user = [(n, None, (lambda n=n: self.load_preset(n))) for n in sorted(self.cfg['user_presets'])]
        load = builtin + ([None] + user if user else []) + [
            None, ('_Auto-load preset for this file', None, self.load_auto_preset),
            ('_Default', None, self.load_default_preset), None,
            ('From _EQF file...', None, self.import_eqf)]
        return [
            ('_Load', load),
            ('_Save', [('_Preset...', None, self.save_preset_dialog),
                       ('_Auto-load preset for this file', None, self.save_auto_preset),
                       ('_Default', None, self.save_default_preset), None,
                       ('To _EQF file...', None, self.export_eqf)]),
            ('_Delete', [('_Preset...', None, self.delete_preset_dialog),
                         ('_Auto-load preset for this file', None, self.delete_auto_preset)]),
            None,
            ('_Reset to flat', None, lambda: self.load_preset('Flat')),
        ]

    def _main_spec(self):
        c = self.cfg
        themes = [(n, None, (lambda n=n: self.set_theme(n)), n == c['theme']) for n in THEMES]
        return [
            ('_About Wavedeck...', 'Ctrl+F1', self.about),
            None,
            ('_Play', [('_File...', 'L', lambda: self.open_files(True)),
                       ('_URL...', 'Ctrl+L', lambda: self.open_url(True)),
                       ('F_older...', 'Shift+L', lambda: self.open_folder(True)),
                       None,
                       ('_Bookmark', self._bookmark_items())]),
            ('View _file info...', 'Alt+3', self.file_info),
            ('_Bookmarks', [('_Edit bookmarks...', 'Ctrl+Alt+I', self.edit_bookmarks),
                            ('_Add current as bookmark', 'Ctrl+Alt+B', self.add_bookmark)]),
            None,
            ('Playlist _Editor', 'Alt+E', self.toggle_pl_panel, c['show_pl']),
            ('E_qualizer', 'Alt+G', self.toggle_eq_panel, c['show_eq']),
            None,
            ('_Options', [('_Preferences...', 'Ctrl+P', self.preferences),
                          ('_Themes', themes),
                          None,
                          ('Time _elapsed', 'Ctrl+T', lambda: self._set_time_mode(False), not c['time_remaining']),
                          ('Time re_maining', 'Ctrl+T', lambda: self._set_time_mode(True), c['time_remaining']),
                          None,
                          ('_Always on top', 'Ctrl+A', lambda: self.set_on_top(not c['always_on_top']),
                           c['always_on_top']),
                          ('_Zoom', [('%d%%' % round(z * 100), None, (lambda z=z: self.set_scale(z)),
                                      abs(self.scale - z) < 0.01) for z in self.ZOOMS] + [
                              None, ('Zoom _in', 'Ctrl++', lambda: self.zoom_step(1)),
                              ('Zoom _out', 'Ctrl+-', lambda: self.zoom_step(-1))]),
                          ('_Double size (200%)', 'Ctrl+D', self.toggle_double, self.scale == 2.0),
                          ('Window _shade', 'Ctrl+W', self.toggle_shade, c['shade']),
                          ('Scroll song _title', None, self._toggle_autoscroll, c['autoscroll']),
                          None,
                          ('_Repeat', 'R', self.toggle_repeat, c['repeat']),
                          ('_Shuffle', 'S', self.toggle_shuffle, c['shuffle']),
                          ('_Manual playlist advance', 'Shift+R', self.toggle_manual_advance,
                           c['manual_advance'])]),
            ('Play_back', [('P_revious', 'Z', self.prev_track),
                           ('_Play', 'X', self.play),
                           ('P_ause', 'C', self.pause_toggle),
                           ('_Stop', 'V', self.stop),
                           ('_Next', 'B', self.next_track),
                           None,
                           ('Stop w/ fa_deout', 'Shift+V', lambda: self.engine.fade_stop(c['fade_seconds'])),
                           ('Stop after _current', 'Ctrl+V', self.toggle_stop_after_current,
                            self.stop_after_current),
                           ('_Back 5 seconds', 'Left', lambda: self.seek_rel(-5)),
                           ('_Fwd 5 seconds', 'Right', lambda: self.seek_rel(5)),
                           ('S_tart of list', 'Ctrl+Z', self.start_of_list),
                           ('_End of list', 'Ctrl+B', self.end_of_list),
                           ('10 t_racks back', 'Num 1', lambda: self.skip_tracks(-10)),
                           ('10 trac_ks fwd', 'Num 3', lambda: self.skip_tracks(10)),
                           None,
                           ('_Jump to time...', 'Ctrl+J', self.jump_to_time),
                           ('Ju_mp to file...', 'J', self.jump_to_file)]),
            ('_Visualization', [('_Spectrum analyser', None, lambda: self._set_vis('spectrum'),
                                 c['vis_mode'] == 'spectrum'),
                                ('_Oscilloscope', None, lambda: self._set_vis('scope'), c['vis_mode'] == 'scope'),
                                ('O_ff', None, lambda: self._set_vis('off'), c['vis_mode'] == 'off'),
                                None,
                                ('_MilkDrop', 'Ctrl+Shift+K', self.toggle_milkdrop, bool(self.milkdrop)),
                                ('_Choose MilkDrop preset...', 'Ctrl+K', self.milkdrop_choose),
                                ('MilkDrop _settings...', 'Alt+K', self.milkdrop_settings),
                                ('MilkDrop _3 (preview)', None, self.toggle_milkdrop3, bool(self.milkdrop3)),
                                ('Choose MilkDrop 3 pr_eset...', None, self.milkdrop3_choose),
                                ('MilkDrop 3 se_ttings...', None, self.milkdrop3_settings),
                                ('<< Get more MilkDrop _presets! >>', None,
                                 lambda: self._launch(MD.PRESET_COLLECTION_URL))]),
            ('_Themes', themes),
            None,
            ('Keyboard _shortcuts', 'F1', self.shortcuts),
            None,
            ('E_xit', 'Ctrl+Q', self.quit_app),
        ]

    def _set_time_mode(self, rem):
        self.cfg['time_remaining'] = rem
        self.main.queue_draw()

    def _set_vis(self, m):
        self.cfg['vis_mode'] = m

    def _toggle_autoscroll(self):
        self.cfg['autoscroll'] = not self.cfg['autoscroll']

    def _pl_sort_spec(self):
        return [('Sort list by _title', 'Ctrl+Shift+1', lambda: self.pl.sort('title')),
                ('Sort list by _filename', 'Ctrl+Shift+2', lambda: self.pl.sort('filename')),
                ('Sort list by _path and filename', 'Ctrl+Shift+3', lambda: self.pl.sort('path')),
                None,
                ('R_everse list', 'Ctrl+R', lambda: self.pl.sort('reverse')),
                ('_Randomize list', 'Ctrl+Shift+R', lambda: self.pl.sort('random'))]

    def popup_menu(self, name, ev):
        c = self.cfg
        specs = {
            'time': lambda: [('Time _elapsed', 'Ctrl+T', lambda: self._set_time_mode(False), not c['time_remaining']),
                             ('Time re_maining', 'Ctrl+T', lambda: self._set_time_mode(True), c['time_remaining'])],
            'vis': lambda: self._main_spec()[-6][1],
            'title': lambda: [('View _file info...', 'Alt+3', self.file_info),
                              ('_Jump to file...', 'J', self.jump_to_file),
                              ('Jump to _time...', 'Ctrl+J', self.jump_to_time),
                              ('_Autoscroll song name', None, self._toggle_autoscroll, c['autoscroll'])],
            'prev': lambda: [('_Previous', 'Click', self.prev_track),
                             ('_Start of list', 'Ctrl+Click', self.start_of_list),
                             ('_Rewind 5 seconds', 'Shift+Click', lambda: self.seek_rel(-5))],
            'play': lambda: [('_Play/restart', 'Click', self.play),
                             ('Open _URL...', 'Ctrl+Click', lambda: self.open_url(True)),
                             ('Open _file...', 'Shift+Click', lambda: self.open_files(True))],
            'pause': lambda: [('_Pause/Unpause', 'Click', self.pause_toggle)],
            'stop': lambda: [('_Stop', 'Click', self.stop),
                             ('Stop w/ _fadeout', 'Shift+Click', lambda: self.engine.fade_stop(c['fade_seconds'])),
                             ('Stop after _current', 'Ctrl+Click', self.toggle_stop_after_current,
                              self.stop_after_current)],
            'next': lambda: [('_Next', 'Click', self.next_track),
                             ('_Fast-forward 5 seconds', 'Shift+Click', lambda: self.seek_rel(5)),
                             ('_End of list', 'Ctrl+Click', self.end_of_list)],
            'eject': lambda: [('Open _file...', 'Click', lambda: self.open_files(True)),
                              ('Open f_older...', 'Shift+Click', lambda: self.open_folder(True)),
                              ('Open _URL...', 'Ctrl+Click', lambda: self.open_url(True))],
            'seek': lambda: [('_Jump to time...', 'Ctrl+J', self.jump_to_time),
                             ('_Rewind 5 seconds', 'Left', lambda: self.seek_rel(-5)),
                             ('_Forward 5 seconds', 'Right', lambda: self.seek_rel(5))],
            'shuffle': lambda: [('_Shuffle', 'S', self.toggle_shuffle, c['shuffle'])],
            'repeat': lambda: [('_Repeat', 'R', self.toggle_repeat, c['repeat']),
                               ('_Manual playlist advance', 'Shift+R', self.toggle_manual_advance,
                                c['manual_advance'])],
            'eqbtn': lambda: [('Graphic e_qualizer', 'Alt+G', self.toggle_eq_panel, c['show_eq'])],
            'plbtn': lambda: [('Playlist _editor', 'Alt+E', self.toggle_pl_panel, c['show_pl'])],
            'eq_on': lambda: [('_EQ enabled', 'N', self.toggle_eq_enabled, c['eq_enabled'])],
            'milkdrop': self._milkdrop_spec,
            'eq_auto': lambda: [('EQ _auto-loading enabled', 'A', self.toggle_eq_auto, c['eq_auto'])],
            'presets': self._preset_spec,
            'pl_add': lambda: [('Add _file(s)...', 'L', lambda: self.open_files(False)),
                               ('Add f_older...', 'Shift+L', lambda: self.open_folder(False)),
                               ('Add _URL...', 'Ctrl+L', lambda: self.open_url(False))],
            'pl_rem': lambda: [('_Remove selected', 'Delete', self.remove_selected),
                               ('Crop _selected', 'Ctrl+Delete', self.crop_selected),
                               ('_Clear playlist', 'Ctrl+Shift+Delete', self.clear_playlist),
                               None,
                               ('Remove _missing files', 'Alt+Delete', self.remove_missing),
                               ('Move selected files to _Trash...', None, self.trash_selected)],
            'pl_sel': lambda: [('Select _all', 'Ctrl+A', self.select_all),
                               ('Select _none', None, lambda: self.pl.select_all(False)),
                               ('_Invert selection', 'Ctrl+I', self.pl.invert_selection)],
            'pl_misc': lambda: [('_Sort', self._pl_sort_spec()),
                                ('File _info...', 'Alt+3', self.file_info),
                                ('_Generate HTML playlist', 'Ctrl+Alt+G', self.html_export),
                                ('_Rebuild titles on selection', 'Ctrl+Alt+E', self.rescan_selected)],
            'pl_list': lambda: [('_New playlist (clear)', 'Ctrl+N', self.new_playlist),
                                ('_Open playlist...', 'Ctrl+O', self.open_playlist),
                                ('_Save playlist...', 'Ctrl+S', self.save_playlist_dialog)],
            'pl_ctx': lambda: [('_Play item(s)', 'Enter', self.play_entry_selected),
                               None,
                               ('_Remove item(s)', 'Delete', self.remove_selected),
                               ('_Crop items', 'Ctrl+Delete', self.crop_selected),
                               None,
                               ('_View file info...', 'Alt+3', self.file_info),
                               ('_Bookmark item(s)', None, lambda: self.add_bookmark(self.pl.selected())),
                               ('Play _next', None, lambda: [self.play_next_after_current(e)
                                                             for e in reversed(self.pl.selected())]),
                               None,
                               ('_Sort', self._pl_sort_spec()),
                               ('Explore item(s) _folder', 'Ctrl+F', self.explore_folder)],
        }
        spec = specs[name]()
        self._popup(self._menu_from(spec), ev, self.milkdrop if name == 'milkdrop' else None)

    def popup_main_menu(self, ev):
        self._popup(self._menu_from(self._main_spec()), ev)

    def _popup(self, menu, ev, attach=None):
        menu.attach_to_widget(attach or self.win, None)
        menu.show_all()
        self._menu = menu
        if ev is None and Gtk.get_current_event() is None:
            menu.popup_at_widget(self.main, Gdk.Gravity.NORTH_WEST, Gdk.Gravity.NORTH_WEST, None)
        else:
            menu.popup_at_pointer(ev)

    # ================================================================ keyboard
    def _build_keys(self):
        pl_focus = lambda: self.focus_panel is self.plp and self.cfg['show_pl']
        eq_focus = lambda: self.focus_panel is self.eqp and self.cfg['show_eq']
        not_pl = lambda: not pl_focus()
        # (accelerator, label for help, callback, scope predicate or None)
        k = [
            ('z', 'Previous track', self.prev_track, None),
            ('x', 'Play / restart', self.play, None),
            ('c', 'Pause', self.pause_toggle, None),
            ('v', 'Stop', self.stop, None),
            ('b', 'Next track', self.next_track, None),
            ('<Shift>v', 'Stop with fade-out', lambda: self.engine.fade_stop(self.cfg['fade_seconds']), None),
            ('<Ctrl>v', 'Stop after current', self.toggle_stop_after_current, None),
            ('Left', 'Back 5 seconds', lambda: self.seek_rel(-5), None),
            ('Right', 'Forward 5 seconds', lambda: self.seek_rel(5), None),
            ('Up', 'Volume up (playlist: move selection)', lambda: self.change_volume(0.02), not_pl),
            ('Down', 'Volume down', lambda: self.change_volume(-0.02), not_pl),
            ('Up', None, lambda: self.plp.key_nav('up'), pl_focus),
            ('Down', None, lambda: self.plp.key_nav('down'), pl_focus),
            ('<Shift>Up', None, lambda: self.plp.key_nav('up', True), pl_focus),
            ('<Shift>Down', None, lambda: self.plp.key_nav('down', True), pl_focus),
            ('<Alt>Up', 'Move selected entries up', lambda: self.pl.move_selected(-1), pl_focus),
            ('<Alt>Down', 'Move selected entries down', lambda: self.pl.move_selected(1), pl_focus),
            ('Page_Up', None, lambda: self.plp.key_nav('pgup'), pl_focus),
            ('Page_Down', None, lambda: self.plp.key_nav('pgdn'), pl_focus),
            ('Home', None, lambda: self.plp.key_nav('home'), pl_focus),
            ('End', None, lambda: self.plp.key_nav('end'), pl_focus),
            ('Return', 'Play selected entry', self.play_entry_selected, pl_focus),
            ('KP_Enter', None, self.play_entry_selected, pl_focus),
            ('Delete', 'Remove selected entries', self.remove_selected, pl_focus),
            ('<Ctrl>Delete', 'Crop selection', self.crop_selected, pl_focus),
            ('<Ctrl><Shift>Delete', 'Clear playlist', self.clear_playlist, None),
            ('<Alt>Delete', 'Remove missing files', self.remove_missing, None),
            ('l', 'Open file(s)', lambda: self.open_files(not pl_focus()), None),
            ('<Shift>l', 'Open folder', lambda: self.open_folder(not pl_focus()), None),
            ('<Ctrl>l', 'Open URL', lambda: self.open_url(not pl_focus()), None),
            ('j', 'Jump to file', self.jump_to_file, None),
            ('<Ctrl>j', 'Jump to time', self.jump_to_time, None),
            ('r', 'Repeat', self.toggle_repeat, None),
            ('s', 'Shuffle', self.toggle_shuffle, None),
            ('<Shift>r', 'Manual playlist advance', self.toggle_manual_advance, None),
            ('<Ctrl>t', 'Toggle elapsed/remaining time', self.toggle_time_mode, None),
            ('<Ctrl>a', 'Always on top (playlist: select all)', lambda: self.set_on_top(not self.cfg['always_on_top']),
             not_pl),
            ('<Ctrl>a', None, self.select_all, pl_focus),
            ('<Ctrl><Alt>a', None, self.select_all, None),
            ('<Ctrl>i', 'Invert selection', self.pl.invert_selection, None),
            ('<Ctrl>d', 'Double size (200%)', self.toggle_double, None),
            ('<Ctrl><Shift>k', 'MilkDrop visualizer on/off', self.toggle_milkdrop, None),
            ('<Ctrl>k', 'Choose MilkDrop preset', self.milkdrop_choose, None),
            ('<Alt>k', 'MilkDrop settings', self.milkdrop_settings, None),
            ('<Ctrl>plus', 'Zoom in', lambda: self.zoom_step(1), None),
            ('<Ctrl>equal', None, lambda: self.zoom_step(1), None),
            ('<Ctrl>KP_Add', None, lambda: self.zoom_step(1), None),
            ('<Ctrl>minus', 'Zoom out', lambda: self.zoom_step(-1), None),
            ('<Ctrl>KP_Subtract', None, lambda: self.zoom_step(-1), None),
            ('<Ctrl>0', 'Zoom 150%', lambda: self.set_scale(1.5), None),
            ('<Ctrl>w', 'Window shade', self.toggle_shade, None),
            ('<Alt>e', 'Show/hide playlist editor', self.toggle_pl_panel, None),
            ('<Alt>g', 'Show/hide equalizer', self.toggle_eq_panel, None),
            ('<Alt>3', 'File info', self.file_info, None),
            ('<Ctrl>p', 'Preferences', self.preferences, None),
            ('<Ctrl>F1', 'About', self.about, None),
            ('F1', 'Keyboard shortcuts', self.shortcuts, None),
            ('<Ctrl>z', 'Start of list', self.start_of_list, None),
            ('<Ctrl>b', 'End of list', self.end_of_list, None),
            ('KP_1', '10 tracks back', lambda: self.skip_tracks(-10), None),
            ('KP_End', None, lambda: self.skip_tracks(-10), None),
            ('KP_3', '10 tracks forward', lambda: self.skip_tracks(10), None),
            ('KP_Page_Down', None, lambda: self.skip_tracks(10), None),
            ('<Ctrl>n', 'New playlist', self.new_playlist, None),
            ('<Ctrl>o', 'Open playlist', self.open_playlist, None),
            ('<Ctrl>s', 'Save playlist', self.save_playlist_dialog, None),
            ('<Ctrl><Shift>1', 'Sort by title', lambda: self.pl.sort('title'), None),
            ('<Ctrl><Shift>2', 'Sort by filename', lambda: self.pl.sort('filename'), None),
            ('<Ctrl><Shift>3', 'Sort by path', lambda: self.pl.sort('path'), None),
            ('<Ctrl>r', 'Reverse list', lambda: self.pl.sort('reverse'), None),
            ('<Ctrl><Shift>r', 'Randomize list', lambda: self.pl.sort('random'), None),
            ('<Ctrl><Alt>b', 'Bookmark current', self.add_bookmark, None),
            ('<Ctrl><Alt>i', 'Edit bookmarks', self.edit_bookmarks, None),
            ('<Ctrl><Alt>g', 'Generate HTML playlist', self.html_export, None),
            ('<Ctrl><Alt>e', 'Rebuild titles on selection', self.rescan_selected, None),
            ('<Ctrl>f', 'Explore item folder', self.explore_folder, None),
            ('n', 'EQ on/off (equalizer focused)', self.toggle_eq_enabled, eq_focus),
            ('a', 'EQ auto-load (equalizer focused)', self.toggle_eq_auto, eq_focus),
            ('space', 'Play/pause', self.pause_toggle_or_play, None),
            ('XF86AudioPlay', None, self.pause_toggle_or_play, None),
            ('XF86AudioPause', None, self.pause_toggle, None),
            ('XF86AudioStop', None, self.stop, None),
            ('XF86AudioNext', None, self.next_track, None),
            ('XF86AudioPrev', None, self.prev_track, None),
            ('<Ctrl>q', 'Quit', self.quit_app, None),
            ('<Alt>F4', None, self.quit_app, None),
        ]
        self.keys = k
        mask = Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.SHIFT_MASK | Gdk.ModifierType.MOD1_MASK
        self._mask = mask
        self._keymap = []
        for accel, label, cb, scope in k:
            kv, mods = Gtk.accelerator_parse(accel)
            if kv:
                self._keymap.append((Gdk.keyval_to_lower(kv), int(mods & mask), cb, scope))

    def _on_key(self, w, ev):
        mods = int(ev.state & self._mask)
        cands = {Gdk.keyval_to_lower(ev.keyval)}
        km = Gdk.Keymap.get_for_display(Gdk.Display.get_default())
        ok, base, _g, _l, _c = km.translate_keyboard_state(ev.hardware_keycode, 0, 0)
        if ok:
            cands.add(Gdk.keyval_to_lower(base))
        for kv, m, cb, scope in self._keymap:
            if kv in cands and m == mods and (scope is None or scope()):
                cb()
                self.redraw()
                return True
        return False


def main():
    GLib.set_prgname('wavedeck')
    GLib.set_application_name('Wavedeck')
    app = WavedeckApp()
    return app.run(sys.argv)
