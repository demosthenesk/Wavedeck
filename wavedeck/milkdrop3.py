"""MilkDrop 3 visualizer window (preview).

A separate, independent engine next to the MilkDrop 2 viewer (milkdrop.py / projectM):
libmilkdrop3 is Wavedeck's own native C++/OpenGL port of the BSD-licensed MilkDrop 3 sources
(native/milkdrop3). It renders MilkDrop 1/2/3 presets with warp and composite pixel shaders, and
since 1.4.0 the MilkDrop 3 features: double presets (.milk2) with 30 blending patterns, mash-ups,
colours and effects, shader locks, hard-cut modes, sprites and messages, the MilkDrop 3 keys and
an MilkDrop 3-like menu bar.

Preset lists of 100 000+ files are scanned in a background thread (and cached), and the preset
list fills and filters without stalls.  Presets are switched only when their shaders are ready
(the engine prepares them in the background), so the picture never stops.

The window reuses the offscreen EGL context and the audio buffer of the MilkDrop 2 viewer
without changing them.
"""
import ctypes
import hashlib
import os
import threading
import time

import cairo
import gi
gi.require_version('Gtk', '3.0')
gi.require_version('Gdk', '3.0')
from gi.repository import Gtk, Gdk, GLib, Pango

from . import milkdrop as MD
from . import milkdrop3_ui as UI
from . import md3_editor as ED
from . import md3_editmenu as EM

HERE = os.path.dirname(os.path.abspath(__file__))
# ".mil" files in big collections are presets whose names were cut at 8.3 / 255 characters
PRESET_EXT = ('.milk', '.mil', '.milk2', '.milk3')
MESH_SIZES = ['32x24', '48x36', '64x48', '96x72', '128x96']

_lib = None
_lib_error = None


def _candidates():
    if os.environ.get('WAVEDECK_MD3_LIB'):
        yield os.environ['WAVEDECK_MD3_LIB']
    appdir = os.environ.get('APPDIR')
    if appdir:
        yield os.path.join(appdir, 'usr', 'lib', 'x86_64-linux-gnu', 'libmilkdrop3.so.0')
    yield os.path.join(HERE, 'lib', 'libmilkdrop3.so.0')
    # development tree: <src>/native/milkdrop3/build
    yield os.path.join(os.path.dirname(HERE), 'native', 'milkdrop3', 'build', 'libmilkdrop3.so.0')
    yield 'libmilkdrop3.so.0'


def _load_library():
    global _lib, _lib_error
    if _lib is not None or _lib_error is not None:
        return _lib
    lib = None
    for c in _candidates():
        try:
            lib = ctypes.CDLL(c)
            break
        except OSError:
            continue
    if lib is None:
        _lib_error = 'libmilkdrop3 was not found'
        return None
    vp, cp, f, i, u = ctypes.c_void_p, ctypes.c_char_p, ctypes.c_float, ctypes.c_int, ctypes.c_uint
    sig = {
        'md3_version': ([], cp), 'md3_create': ([], vp), 'md3_create_error': ([], cp),
        'md3_destroy': ([vp], None), 'md3_render': ([vp, i, i], None),
        'md3_add_pcm': ([vp, ctypes.POINTER(f), i], None),
        'md3_load_preset_file': ([vp, cp, f], i), 'md3_load_preset_text': ([vp, cp, cp, f], i),
        'md3_set_playlist': ([vp, ctypes.POINTER(cp), i], None),
        'md3_next': ([vp, i], i), 'md3_prev': ([vp], i), 'md3_random': ([vp, i], i),
        'md3_set_random_order': ([vp, i], None), 'md3_set_locked': ([vp, i], None),
        'md3_set_skip_shader_presets': ([vp, i], None),
        'md3_get_locked': ([vp], i), 'md3_set_fps': ([vp, f], None), 'md3_set_mesh': ([vp, i, i], None),
        'md3_set_time_between_presets': ([vp, f, f], None), 'md3_set_blend_times': ([vp, f, f], None),
        'md3_set_hard_cuts': ([vp, i, f, f], None),
        'md3_get_preset_name': ([vp], cp), 'md3_get_preset_path': ([vp], cp),
        'md3_get_playlist_index': ([vp], i), 'md3_get_preset_serial': ([vp], u),
        'md3_preset_uses_shaders': ([vp], i), 'md3_get_preset_rating': ([vp], f),
        'md3_get_last_error': ([vp], cp), 'md3_get_error_serial': ([vp], u), 'md3_get_fps': ([vp], f),
        'md3_get_audio_levels': ([vp, ctypes.POINTER(f)], None), 'md3_is_blending': ([vp], i),
        'md3_set_texture_dirs': ([vp, cp], None), 'md3_set_shader_cache_dir': ([vp, cp], None),
        'md3_get_shader_status': ([vp], i), 'md3_get_shader_log': ([vp], cp),
        # phase 3
        'md3_load_pending': ([vp], i), 'md3_load_index': ([vp, i, f], i),
        'md3_set_prefetch': ([vp, i], None), 'md3_prefetch_ready': ([vp], i),
        'md3_pattern_name': ([i], cp), 'md3_pattern_count': ([], i),
        'md3_set_double_mode': ([vp, i], None), 'md3_get_double_mode': ([vp], i), 'md3_get_double_shown': ([vp], i),
        'md3_set_sample_rate': ([vp, i], None), 'md3_set_mouse': ([vp, f, f, i], None),
        'md3_preset_uses_mouse': ([vp], i),
        'md3_get_extra': ([vp, ctypes.POINTER(ctypes.c_double), i], i), 'md3_extra_name': ([i], cp),
        'md3_set_pattern_mode': ([vp, i], None), 'md3_get_pattern_mode': ([vp], i),
        'md3_get_current_pattern': ([vp], i), 'md3_next_pattern': ([vp, i], None),
        'md3_set_reverse_patterns': ([vp, i], None), 'md3_get_reverse_patterns': ([vp], i),
        'md3_step_forced_progress': ([vp], None), 'md3_release_forced_progress': ([vp], None),
        'md3_set_forced_progress': ([vp, f], None), 'md3_get_forced_progress': ([vp], f),
        'md3_get_blend_progress': ([vp], f),
        'md3_set_direction_mode': ([vp, i], None), 'md3_get_direction_mode': ([vp], i),
        'md3_swap_double': ([vp], None), 'md3_reroll_pattern': ([vp], None),
        'md3_set_blocked_slot': ([vp, i], None), 'md3_get_blocked_slot': ([vp], i),
        'md3_get_slot_name': ([vp, i], cp), 'md3_get_slot_path': ([vp, i], cp),
        'md3_export_preset': ([vp, i], cp),
        'md3_set_shader_lock': ([vp, i], None), 'md3_cycle_shader_lock': ([vp], None),
        'md3_get_shader_lock': ([vp], i),
        'md3_mini_mashup': ([vp], i), 'md3_deep_mashup': ([vp], i), 'md3_undo': ([vp, i], i),
        'md3_random_shader': ([vp, i], i), 'md3_load_mashup': ([vp, ctypes.POINTER(cp)], i),
        'md3_toggle_effect': ([vp, cp], i), 'md3_effect_on': ([vp, cp], i), 'md3_effects_on': ([vp], cp),
        'md3_cycle_f11': ([vp], i), 'md3_f11_name': ([i], cp),
        'md3_color': ([vp, i], i), 'md3_color_undo': ([vp], i),
        'md3_brightness': ([vp, i], i), 'md3_sharpness': ([vp, i], i),
        'md3_cycle_wave_mode': ([vp, i], None), 'md3_get_wave_mode': ([vp], i),
        'md3_set_hard_cut_mode': ([vp, i], None), 'md3_get_hard_cut_mode': ([vp], i),
        'md3_get_values': ([vp, i], cp),
        'md3_set_sprite_dirs': ([vp, cp], None), 'md3_sprite_load_image': ([vp, cp], i),
        'md3_sprite_launch': ([vp, cp, i], i), 'md3_sprite_kill': ([vp, i], None),
        'md3_sprite_unblock': ([vp], i), 'md3_sprite_set': ([vp], i),
        'md3_sprite_prop': ([vp, cp, f], i), 'md3_sprite_info': ([vp], cp), 'md3_sprite_count': ([vp], i),
        # phase 5: the preset editor
        'md3_get_preset_errors': ([vp], cp), 'md3_apply_edit': ([vp, cp, cp, cp, i], i),
        'md3_set_preset_values': ([vp, cp, i], i), 'md3_effect_list': ([], cp),
    }
    try:
        for name, (args, res) in sig.items():
            fn = getattr(lib, name)
            fn.argtypes = args
            fn.restype = res
    except AttributeError as ex:
        _lib_error = 'libmilkdrop3 is too old: %s' % ex
        return None
    _lib = lib
    return lib


def available():
    return _load_library() is not None


def library_error():
    _load_library()
    return _lib_error


def version():
    lib = _load_library()
    return lib.md3_version().decode() if lib else None


def preset_folders(cfg):
    """The MilkDrop 3 preset folders (several folders, or one parent folder, can be set), plus the
    folder where presets saved with S go."""
    v = cfg.get('milkdrop3_presets') or []
    if isinstance(v, str):
        v = [v] if v else []
    out = []
    for p in v:
        if p and os.path.isdir(p) and p not in out:
            out.append(p)
    if not out:
        p = cfg.get('milkdrop_presets') or ''
        out = [p] if p and os.path.isdir(p) else [MD.SAMPLE_PRESETS]
        if os.path.isdir(UI.bundled_presets()):
            out.append(UI.bundled_presets())
    mine = UI.user_dir('presets')
    if mine not in out:
        out.append(mine)
    return out


def texture_dirs(cfg):
    """Texture folders: the configured ones, then 'textures' next to / inside each preset folder."""
    out = []
    cands = list(cfg.get('milkdrop3_textures') or [])
    if isinstance(cfg.get('milkdrop3_textures'), str):
        cands = [cfg['milkdrop3_textures']]
    cands.append(cfg.get('milkdrop_textures') or '')
    for f in preset_folders(cfg):
        cands += [os.path.join(os.path.dirname(f.rstrip('/')), 'textures'), os.path.join(f, 'textures')]
    for p in cands:
        if p and os.path.isdir(p) and os.path.realpath(p) not in [os.path.realpath(x) for x in out]:
            out.append(p)
    return out


def sprite_dirs(cfg):
    """Folders searched for sprite pictures (after the preset's own folder and its parent)."""
    out = []
    for p in list(cfg.get('milkdrop3_sprite_dirs') or []) + [UI.data_dir(), UI.user_dir('sprites'), UI.config_dir()]:
        if p and os.path.isdir(p) and p not in out:
            out.append(p)
    for f in preset_folders(cfg):
        for c in (os.path.join(os.path.dirname(f.rstrip('/')), 'sprites'), os.path.join(f, 'sprites')):
            if os.path.isdir(c) and c not in out:
                out.append(c)
    return out


def _cache_dir():
    base = os.environ.get('XDG_CACHE_HOME') or os.path.join(os.path.expanduser('~'), '.cache')
    return os.path.join(base, 'wavedeck', 'md3')


def _walk(folder, items, dirs_seen):
    """os.scandir() recursion: about 10x faster than os.walk + stat on huge flat folders."""
    stack = [folder]
    while stack:
        d = stack.pop()
        try:
            rd = os.path.realpath(d)
            if rd in dirs_seen:
                continue
            dirs_seen[rd] = os.stat(d).st_mtime_ns
            with os.scandir(d) as it:
                for e in it:
                    n = e.name
                    try:
                        if e.is_dir():
                            if not n.startswith('.'):   # hidden folders are skipped, not files:
                                stack.append(e.path)     # presets named ".. Foo.milk" exist
                        elif n.lower().endswith(PRESET_EXT):
                            items.append(e.path)
                    except OSError:
                        pass
        except OSError:
            continue


def _cache_file(folders):
    h = hashlib.sha1('\n'.join(folders).encode('utf-8', 'surrogateescape')).hexdigest()[:16]
    return os.path.join(_cache_dir(), 'presets-%s.lst' % h)


def load_cached_presets(folders):
    """The cached preset list, if no scanned folder changed since (checks only folder mtimes)."""
    try:
        with open(_cache_file(folders), 'r', encoding='utf-8', errors='surrogateescape') as f:
            head = f.readline().rstrip('\n')
            if head != 'wavedeck-md3-presets 2':
                return None
            ndirs = int(f.readline())
            for _ in range(ndirs):
                mt, _, d = f.readline().rstrip('\n').partition(' ')
                if os.stat(d).st_mtime_ns != int(mt):
                    return None
            return [l.rstrip('\n') for l in f if l.strip()]
    except (OSError, ValueError):
        return None


def scan_presets(folders):
    items, dirs_seen = [], {}
    for f in folders:
        _walk(f, items, dirs_seen)
    # preset names first (what the user sees), full path as the tie-break
    items = sorted(set(items), key=lambda p: (os.path.basename(p).lower(), p))
    try:
        os.makedirs(_cache_dir(), exist_ok=True)
        tmp = _cache_file(folders) + '.tmp'
        with open(tmp, 'w', encoding='utf-8', errors='surrogateescape') as f:
            f.write('wavedeck-md3-presets 2\n%d\n' % len(dirs_seen))
            for d, mt in dirs_seen.items():
                f.write('%d %s\n' % (mt, d))
            f.write('\n'.join(items))
            f.write('\n')
        os.replace(tmp, _cache_file(folders))
    except OSError:
        pass
    return items


def _b(s):
    return s.encode('utf-8', 'surrogateescape')


def _s(b):
    return (b or b'').decode('utf-8', 'surrogateescape')


class MilkDrop3Window(Gtk.Window):
    def __init__(self, app):
        super().__init__(title='Wavedeck MilkDrop 3 (preview)')
        self.app = app
        self.cfg = app.cfg
        self.lib = _load_library()
        self.off = None
        self.eng = None
        self.buf = None
        self.surface = None
        self.render_size = (0, 0)
        self.presets = []
        self.folders = None
        self.scanning = False
        self.audio = MD.AudioBuffer()
        self.fullscreen_on = False
        self.serial = 0
        self.err_serial = 0
        self._loop_id = 0
        self._label_id = 0
        self._playlist_c = None
        self._status_pending = False
        self.ratings = UI.Ratings()
        self.playlist = UI.Playlist()
        self.using_playlist = None        # a loaded playlist .txt (None = the preset folders)
        self.help_on = False
        self.values_page = 0              # N: 0 off, 1 live values, 2 q variables
        self.plist = None                 # L: the preset list
        self.mash = None                  # M: the mash-up menu
        self.delete_mode = False
        self.num_mode = 'sprite'          # K: number keys show sprites or messages
        self.num_buf = ''
        self.messages = []
        self.title_text = None            # song title on screen (Ctrl+T stops it)
        self.title_until = 0
        self.fps_shown = 0.0
        self._fps_frames = 0
        self._fps_t0 = time.time()
        self._drag = None
        self._preset_drag = False
        self._rate = 0
        self._menu_sync = False
        self.blocked = 0
        # phase 5: the preset editor (Ctrl+E) and the m menu
        self.edit_session = None
        self.editor_panel = None
        self.editor_win = None
        self.editor_docked = bool(self.cfg.get('milkdrop3_editor_docked', False))
        self.editmenu = None
        UI.ensure_templates()

        w, h = self.cfg.get('milkdrop3_size') or (960, 540)
        self.set_default_size(int(w), int(h))
        icon = os.path.join(HERE, 'data', 'wavedeck.svg')
        if os.path.exists(icon):
            try:
                self.set_icon_from_file(icon)
            except GLib.Error:
                pass
        vbox = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.menubar = self._build_menubar()
        vbox.pack_start(self.menubar, False, False, 0)
        overlay = Gtk.Overlay()
        self.area = Gtk.DrawingArea()
        self.area.set_can_focus(True)
        self.area.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK |
                             Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.SCROLL_MASK |
                             Gdk.EventMask.LEAVE_NOTIFY_MASK)
        self.area.connect('realize', self._on_realize)
        self.area.connect('unrealize', self._on_unrealize)
        self.area.connect('draw', self._on_draw)
        self.area.connect('button-press-event', self._on_button)
        self.area.connect('button-release-event', self._on_button_release)
        self.area.connect('motion-notify-event', self._on_motion)
        self.area.connect('leave-notify-event', self._on_leave)
        self.area.connect('scroll-event', self._on_scroll)
        overlay.add(self.area)
        self.label = Gtk.Label(halign=Gtk.Align.START, valign=Gtk.Align.END, margin=14)
        self.label.get_style_context().add_class('wd-md-label')
        self.label.set_ellipsize(Pango.EllipsizeMode.END)
        self.label.set_no_show_all(True)
        overlay.add_overlay(self.label)
        overlay.set_overlay_pass_through(self.label, True)
        self.error = Gtk.Label(halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER, wrap=True)
        self.error.get_style_context().add_class('wd-md-error')
        self.error.set_no_show_all(True)
        overlay.add_overlay(self.error)
        # the editor can be docked at the right of the picture
        self.paned = Gtk.Paned(orientation=Gtk.Orientation.HORIZONTAL)
        self.paned.pack1(overlay, True, False)
        self.dock_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.dock_box.set_no_show_all(True)
        self.paned.pack2(self.dock_box, False, False)
        vbox.pack_start(self.paned, True, True, 0)
        self.add(vbox)
        # drag and drop: presets, playlists, folders, pictures (as sprites)
        self.drag_dest_set(Gtk.DestDefaults.ALL, [], Gdk.DragAction.COPY)
        self.drag_dest_add_uri_targets()
        self.connect('drag-data-received', self._on_drop)
        # the CSS classes come from the MilkDrop 2 viewer
        prov = Gtk.CssProvider()
        prov.load_from_data(MD.CSS)
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), prov,
                                                 Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
        prov2 = Gtk.CssProvider()
        prov2.load_from_data(ED.EDITOR_CSS)
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), prov2,
                                                 Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
        self.connect('destroy', lambda *a: self._destroy_editor())
        self.connect('key-press-event', self._on_key)
        self.connect('window-state-event', self._on_state)
        self.connect('configure-event', self._on_configure)
        self.connect('delete-event', self._on_delete)
        self.load_presets()
        self.show_all()
        self.menubar.set_visible(bool(self.cfg.get('milkdrop3_menubar', True)))
        self._apply_window_mode()
        self.area.grab_focus()

    # ------------------------------------------------------------------ presets
    def load_presets(self):
        folders = preset_folders(self.cfg)
        self.folders = folders
        cached = load_cached_presets(folders)
        if cached:
            # start at once with the cached list; a background rescan picks up changes
            self._presets_ready(folders, cached)
        self.scanning = True

        def work():
            t0 = time.time()
            items = scan_presets(folders)
            GLib.idle_add(self._presets_ready, folders, items, time.time() - t0)
        threading.Thread(target=work, daemon=True).start()

    def _presets_ready(self, folders, items, scan_secs=None):
        if folders != self.folders:
            return False
        if scan_secs is not None:
            self.scanning = False
        if items == self.presets:
            return False
        first = not self.presets
        self.presets = items
        if self.eng and self.using_playlist is None:
            self._send_playlist(items)
            if first:
                self._start()
        if not items and scan_secs is not None:
            self.show_text('No presets in %s' % ', '.join(folders), 6)
        elif scan_secs is not None and first:
            self.show_text('%d presets' % len(items), 3)
        return False

    def _send_playlist(self, items):
        arr = (ctypes.c_char_p * max(1, len(items)))(*[_b(p) for p in items])
        self._playlist_c = arr
        self.lib.md3_set_playlist(self.eng, arr, len(items))

    def _start(self):
        last = self.cfg.get('milkdrop3_last')
        if last and os.path.exists(last) and not self._needs_shaders(last):
            self.lib.md3_load_preset_file(self.eng, _b(last), 0.0)
        elif self.presets:
            self.lib.md3_next(self.eng, 1)

    def _needs_shaders(self, path):
        if not self.cfg.get('milkdrop3_skip_shader_presets', False):
            return False
        try:
            with open(path, 'rb') as f:
                data = f.read()
        except OSError:
            return True
        return b'\nwarp_1=' in data or b'\ncomp_1=' in data

    def choose(self, path, blend=None):
        if self.eng and path:
            b = float(self.cfg.get('milkdrop3_blend', 2)) if blend is None else blend
            self.lib.md3_load_preset_file(self.eng, _b(path), b)

    def choose_dialog(self):
        if not self.presets:
            self.show_text('Still scanning the preset folders...' if self.scanning else 'No presets', 3)
            return
        cur = self.cfg.get('milkdrop3_last')
        path = PresetChooser(self, self.presets, cur).pick()
        if path:
            self.choose(path)

    def settings_changed(self, folders_changed):
        self.apply_settings()
        if folders_changed:
            self.presets = []
            self.load_presets()

    def current_path(self):
        return _s(self.lib.md3_get_preset_path(self.eng)) if self.eng else ''

    def current_name(self):
        return _s(self.lib.md3_get_preset_name(self.eng)) if self.eng else ''

    # ------------------------------------------------------------------ actions
    def next(self, smooth=True):
        if self.eng:
            if smooth:
                self.lib.md3_set_blend_times(self.eng, 2.7, float(self.cfg.get('milkdrop3_blend', 2)))
            self.lib.md3_next(self.eng, 0 if smooth else 1)

    def previous(self):
        if self.eng:
            self.lib.md3_prev(self.eng)

    def toggle_random(self):
        self.cfg['milkdrop3_random'] = not self.cfg.get('milkdrop3_random', True)
        if self.eng:
            self.lib.md3_set_random_order(self.eng, int(self.cfg['milkdrop3_random']))
        self.show_text('Random presets: %s' % ('on' if self.cfg['milkdrop3_random'] else 'off (in order)'))

    def toggle_lock(self):
        self.cfg['milkdrop3_locked'] = not self.cfg.get('milkdrop3_locked', False)
        if self.eng:
            self.lib.md3_set_locked(self.eng, int(self.cfg['milkdrop3_locked']))
        self.show_text('Preset %s' % ('locked' if self.cfg['milkdrop3_locked'] else 'unlocked'))

    def step_fps(self):
        cur = int(self.cfg.get('milkdrop3_fps', 60) or 0)
        steps = UI.FPS_STEPS
        nxt = steps[(steps.index(cur) + 1) % len(steps)] if cur in steps else 60
        self.cfg['milkdrop3_fps'] = nxt
        self._restart_loop()
        if self.eng:
            self.lib.md3_set_fps(self.eng, float(nxt or 60))
        self.show_text('%s fps' % (nxt if nxt else 'unlimited'))

    def step_duration(self):
        cur = int(self.cfg.get('milkdrop3_duration', 20))
        steps = UI.DURATION_STEPS
        nxt = steps[(steps.index(cur) + 1) % len(steps)] if cur in steps else 30
        self.cfg['milkdrop3_duration'] = nxt
        self.apply_settings()
        self.show_text('%s between presets' % ('%d sec' % nxt if nxt else 'unlimited time'))

    def step_window_mode(self):
        self.cfg['milkdrop3_window_mode'] = (int(self.cfg.get('milkdrop3_window_mode', 0)) + 1) % 3
        self._apply_window_mode()
        self.show_text('Window: %s' % UI.WINDOW_MODES[self.cfg['milkdrop3_window_mode']])

    def _apply_window_mode(self):
        m = int(self.cfg.get('milkdrop3_window_mode', 0))
        self.set_keep_above(m >= 1)
        self.set_decorated(m != 2)

    def step_hardcut(self):
        m = (int(self.cfg.get('milkdrop3_hardcut_mode', 0)) + 1) % 8
        self.set_hardcut(m)

    def set_hardcut(self, m):
        self.cfg['milkdrop3_hardcut_mode'] = m
        if self.eng:
            self.lib.md3_set_hard_cut_mode(self.eng, m)
        self.show_text('Hard cuts: %s' % ('hardcut%d' % m if m else 'off'))

    def toggle_double(self):
        if not self.eng:
            return
        on = not self.lib.md3_get_double_mode(self.eng)
        self.lib.md3_set_double_mode(self.eng, int(on))
        self.show_text('Double-preset mode %s' % ('on: press Space to add a second preset' if on else 'off'))

    def step_f11(self):
        if self.eng:
            i = self.lib.md3_cycle_f11(self.eng)
            self.show_text('Effect: %s' % _s(self.lib.md3_f11_name(i)))

    def toggle_effect(self, name, label=None):
        if self.eng:
            self.lib.md3_toggle_effect(self.eng, _b(name))
            on = not self.lib.md3_effect_on(self.eng, _b(name))   # (the change applies when compiled)
            self.show_text('%s %s' % (label or name, 'on' if on else 'off'))

    def next_pattern(self):
        if self.eng:
            self.lib.md3_next_pattern(self.eng, 1)
            p = self.lib.md3_get_pattern_mode(self.eng)
            self.cfg['milkdrop3_pattern_mode'] = p
            self.show_text('Pattern %d: %s' % (p, _s(self.lib.md3_pattern_name(p))))

    def set_pattern_mode(self, m):
        if self.eng:
            self.lib.md3_set_pattern_mode(self.eng, m)
        self.cfg['milkdrop3_pattern_mode'] = m
        self.show_text('Blending: %s' % ({-2: 'classic (MilkDrop 2)', -1: 'random pattern'}.get(m) or
                                         'pattern %d %s' % (m, _s(self.lib.md3_pattern_name(m)))))

    def step_forced(self):
        if self.eng:
            self.lib.md3_step_forced_progress(self.eng)
            self.show_text('Blend progress: %d%%' % round(self.lib.md3_get_forced_progress(self.eng) * 100))

    def release_forced(self):
        if self.eng:
            self.lib.md3_release_forced_progress(self.eng)
            self.show_text('Blend progress released')

    def toggle_reverse(self):
        if self.eng:
            r = not self.lib.md3_get_reverse_patterns(self.eng)
            self.lib.md3_set_reverse_patterns(self.eng, int(r))
            self.show_text('Pattern order: %s' % ('reversed' if r else 'normal'))

    def swap_double(self):
        if self.eng:
            self.lib.md3_swap_double(self.eng)
            self.show_text('Preset 1 and preset 2 swapped')

    def step_direction(self):
        if self.eng:
            m = (self.lib.md3_get_direction_mode(self.eng) + 1) % 3
            self.lib.md3_set_direction_mode(self.eng, m)
            self.cfg['milkdrop3_direction'] = m
            self.show_text('Blending direction: %s' % UI.DIRECTION_NAMES[m])

    def reroll(self):
        if self.eng:
            self.lib.md3_reroll_pattern(self.eng)
            self.show_text('New random values for the pattern')

    def toggle_block(self):
        if self.eng:
            self.blocked = 0 if self.lib.md3_get_blocked_slot(self.eng) else 2
            self.lib.md3_set_blocked_slot(self.eng, self.blocked)
            self.show_text('Preset %s' % ('blocked: the other one changes' if self.blocked else 'unblocked'))

    def step_blend_time(self):
        cur = float(self.cfg.get('milkdrop3_blend', 2))
        steps = UI.BLEND_STEPS
        nxt = next((s for s in steps if s > cur + 1e-6), steps[0])
        self.cfg['milkdrop3_blend'] = nxt
        if self.eng:
            self.lib.md3_set_blend_times(self.eng, 2.7, float(nxt))
        self.show_text('Blend time: %g s' % nxt)

    def step_values(self):
        self.values_page = (self.values_page + 1) % 3

    def wave(self, d):
        if self.eng:
            self.lib.md3_cycle_wave_mode(self.eng, d)
            self.show_text('Waveform %d' % self.lib.md3_get_wave_mode(self.eng))

    def shader_lock(self):
        if self.eng:
            self.lib.md3_cycle_shader_lock(self.eng)
            m = self.lib.md3_get_shader_lock(self.eng)
            self.show_text(['All shaders unlocked', 'Comp shader locked', 'Warp shader locked', 'All shaders locked'][m])

    def set_shader_lock(self, m):
        if self.eng:
            self.lib.md3_set_shader_lock(self.eng, m)

    def colors(self, soft=False):
        if self.eng and self.lib.md3_color(self.eng, int(soft)):
            self.show_text('Soft colour change' if soft else 'New colours (C goes back)')

    def colors_back(self):
        if self.eng:
            self.show_text('Previous colours' if self.lib.md3_color_undo(self.eng) else 'No earlier colours')

    def mashup(self, deep):
        if self.eng:
            ok = self.lib.md3_deep_mashup(self.eng) if deep else self.lib.md3_mini_mashup(self.eng)
            self.show_text(('Deep mash-up' if deep else 'Mini mash-up') if ok else 'No presets to mix')

    def mash_back(self, deep):
        if self.eng:
            self.show_text('Back' if self.lib.md3_undo(self.eng, int(deep)) else 'Nothing to go back to')

    def random_shader(self, warp):
        if self.eng and self.lib.md3_random_shader(self.eng, int(warp)):
            self.show_text('Random %s shader' % ('warp' if warp else 'comp'))

    def rate(self, d):
        path = self.current_path()
        if not path:
            return
        cur = self.ratings.get(path, self.lib.md3_get_preset_rating(self.eng))
        v = self.ratings.change(path, d, cur)
        self.show_text('Rating: %s' % ('\u2605' * int(v) + '\u2606' * (5 - int(v))))

    def playlist_add(self):
        path = self.current_path()
        if path:
            n = self.playlist.add(path)
            self.show_text('Added to the playlist (%d)' % n)

    def playlist_remove(self):
        last = self.playlist.remove_last()
        self.show_text('Removed from the playlist: %s' % os.path.basename(last) if last else 'The playlist is empty')

    def load_playlist(self, path=None):
        if path is None:
            fc = Gtk.FileChooserDialog(title='Load a MilkDrop 3 playlist', transient_for=self,
                                       action=Gtk.FileChooserAction.OPEN)
            fc.add_buttons('_Cancel', Gtk.ResponseType.CANCEL, '_Open', Gtk.ResponseType.OK)
            flt = Gtk.FileFilter()
            flt.set_name('Playlists (*.txt)')
            flt.add_pattern('*.txt')
            fc.add_filter(flt)
            fc.set_current_folder(UI.user_dir('playlists'))
            path = fc.get_filename() if fc.run() == Gtk.ResponseType.OK else None
            fc.destroy()
        if not path:
            return
        items = UI.read_playlist(path)
        if not items:
            self.show_text('No presets in %s' % os.path.basename(path))
            return
        self.using_playlist = path
        if self.eng:
            self._send_playlist(items)
            self.lib.md3_next(self.eng, 1)
        self.show_text('Playlist %s: %d presets' % (os.path.basename(path), len(items)))

    def stop_playlist(self):
        self.using_playlist = None
        if self.eng:
            self._send_playlist(self.presets)
        self.show_text('Back to the preset folders')

    def save_preset(self):
        if not self.eng:
            return
        double = bool(self.lib.md3_get_double_shown(self.eng))
        text = _s(self.lib.md3_export_preset(self.eng, 2))
        if not text.strip():
            return
        name = self.current_name() or 'preset'
        if double:
            name = '%s + %s' % (_s(self.lib.md3_get_slot_name(self.eng, 1)), name)
        try:
            path = UI.save_preset_text(text, name, double)
        except OSError as ex:
            self.show_text('Could not save: %s' % ex)
            return
        self.show_text('Saved %s' % path)
        # the new file shows up in the list (the folder is scanned)
        if path not in self.presets:
            self.presets = sorted(self.presets + [path], key=lambda p: (os.path.basename(p).lower(), p))
            if self.eng and self.using_playlist is None:
                self._send_playlist(self.presets)

    def favorite(self):
        try:
            dst = UI.add_favorite(self.current_path())
            self.show_text('Copied to favorites: %s' % dst if dst else 'No preset file to copy')
        except OSError as ex:
            self.show_text('Could not copy: %s' % ex)

    def new_preset(self):
        if self.eng:
            self.lib.md3_load_preset_text(self.eng, b'[preset00]\n', b'new preset', 0.0)

    def open_dialog(self):
        fc = Gtk.FileChooserDialog(title='Open a preset, playlist or picture', transient_for=self,
                                   action=Gtk.FileChooserAction.OPEN)
        fc.add_buttons('_Cancel', Gtk.ResponseType.CANCEL, '_Open', Gtk.ResponseType.OK)
        flt = Gtk.FileFilter()
        flt.set_name('Presets, playlists, pictures')
        for e in ('milk', 'milk2', 'milk3', 'mil', 'txt', 'png', 'jpg', 'jpeg', 'gif', 'bmp'):
            flt.add_pattern('*.' + e)
            flt.add_pattern('*.' + e.upper())
        fc.add_filter(flt)
        path = fc.get_filename() if fc.run() == Gtk.ResponseType.OK else None
        fc.destroy()
        if path:
            self.open_path(path)

    def open_path(self, path):
        low = path.lower()
        if os.path.isdir(path):
            v = list(self.cfg.get('milkdrop3_presets') or [])
            if path not in v:
                v.append(path)
            self.cfg['milkdrop3_presets'] = v
            self.presets = []
            self.load_presets()
            self.show_text('Preset folder added: %s' % path)
        elif low.endswith(UI.PRESET_EXT):
            self.choose(path)
        elif low.endswith('.txt'):
            self.load_playlist(path)
        elif low.endswith(UI.IMAGE_EXT):
            if self.eng and self.lib.md3_sprite_load_image(self.eng, _b(path)) >= 0:
                self.show_text('Sprite: %s (right-drag moves it, the wheel resizes it)' % os.path.basename(path))

    def delete_current(self, path=None):
        path = path or self.current_path()
        if not path or not os.path.isfile(path):
            self.show_text('No preset file to delete')
            return False
        d = Gtk.MessageDialog(transient_for=self, modal=True, message_type=Gtk.MessageType.QUESTION,
                              buttons=Gtk.ButtonsType.YES_NO, text='Move this preset to the trash?')
        d.format_secondary_text(path)
        r = d.run()
        d.destroy()
        if r != Gtk.ResponseType.YES:
            return False
        err = UI.trash_file(path)
        if err:
            self.show_text('Could not delete: %s' % err)
            return False
        if path in self.presets:
            self.presets.remove(path)
            if self.eng and self.using_playlist is None:
                self._send_playlist(self.presets)
        self.show_text('Moved to the trash: %s' % os.path.basename(path))
        if path == self.current_path():
            self.next(False)
        return True

    def rename_preset(self, path):
        if not path or not os.path.isfile(path):
            return None
        d = Gtk.Dialog(title='Rename preset', transient_for=self, modal=True)
        d.add_buttons('_Cancel', Gtk.ResponseType.CANCEL, '_Rename', Gtk.ResponseType.OK)
        d.set_default_response(Gtk.ResponseType.OK)
        stem, ext = os.path.splitext(os.path.basename(path))
        ent = Gtk.Entry(text=stem, activates_default=True)
        d.get_content_area().set_border_width(10)
        d.get_content_area().add(ent)
        d.show_all()
        r = d.run()
        new = ent.get_text().strip()
        d.destroy()
        if r != Gtk.ResponseType.OK or not new or new == stem or '/' in new:
            return None
        dst = os.path.join(os.path.dirname(path), new + ext)
        if os.path.exists(dst):
            self.show_text('A preset with that name exists already')
            return None
        try:
            os.rename(path, dst)
        except OSError as ex:
            self.show_text('Could not rename: %s' % ex)
            return None
        i = self.presets.index(path) if path in self.presets else -1
        if i >= 0:
            self.presets[i] = dst
        return dst

    # sprites and messages
    def sprite_ini(self):
        return UI.find_ini('sprites.ini', self.folders or [])

    def message_ini(self):
        return UI.find_ini('messages.ini', self.folders or [])

    def number_typed(self, digit):
        self.num_buf += str(digit)
        if len(self.num_buf) < 2:
            self.show_text('%s %s_' % ('Sprite' if self.num_mode == 'sprite' else 'Message', self.num_buf), 2)
            return
        n = int(self.num_buf)
        self.num_buf = ''
        if self.num_mode == 'sprite':
            ini = self.sprite_ini()
            ok = bool(ini) and self.eng and self.lib.md3_sprite_launch(self.eng, _b(ini), n)
            if not ok:
                self.show_text('Sprite %02d not found (sprites.ini: %s)' % (n, ini or 'none'))
        else:
            ini = self.message_ini()
            m = UI.load_message(ini, n) if ini else None
            if m:
                self.messages.append(m)
            else:
                self.show_text('Message %02d not found (messages.ini: %s)' % (n, ini or 'none'))

    def toggle_num_mode(self):
        self.num_mode = 'message' if self.num_mode == 'sprite' else 'sprite'
        self.num_buf = ''
        self.show_text('Number keys: %ss' % self.num_mode)

    def sprite_prop(self, key, value=0.0, msg=None):
        if self.eng:
            ok = self.lib.md3_sprite_prop(self.eng, _b(key), float(value))
            if msg:
                self.show_text(msg if ok else 'No sprite to change (load one, or press g)')
            return ok
        return False

    def sprite_blend(self, d):
        if self.sprite_prop('blend_step', d):
            info = _s(self.lib.md3_sprite_info(self.eng)).strip().split('\n')
            cur = [l for l in info if l.startswith('*')]
            self.show_text('Sprite blend: %s' % (cur[-1].split('\t')[2] if cur else '?'))
        else:
            self.show_text('No sprite to change (load one, or press g)')

    def sprite_kill(self, which):
        if self.eng:
            self.lib.md3_sprite_kill(self.eng, which)
            self.show_text(['Newest sprite removed', 'Oldest sprite removed', 'All sprites removed'][which])

    def sprite_unblock(self):
        if self.eng:
            self.show_text('Sprite unblocked: it can be changed now' if self.lib.md3_sprite_unblock(self.eng)
                           else 'No stored sprite to unblock')

    def sprite_set(self):
        if self.eng:
            n = self.lib.md3_sprite_set(self.eng)
            self.show_text('Sprite%d set!' % n if n else 'No sprite to set (or all three slots are used)')

    def sprite_load_dialog(self):
        fc = Gtk.FileChooserDialog(title='Load a sprite picture', transient_for=self, action=Gtk.FileChooserAction.OPEN)
        fc.add_buttons('_Cancel', Gtk.ResponseType.CANCEL, '_Open', Gtk.ResponseType.OK)
        flt = Gtk.FileFilter()
        flt.set_name('Pictures')
        for e in ('png', 'jpg', 'jpeg', 'gif', 'bmp', 'tga'):
            flt.add_pattern('*.' + e)
            flt.add_pattern('*.' + e.upper())
        fc.add_filter(flt)
        path = fc.get_filename() if fc.run() == Gtk.ResponseType.OK else None
        fc.destroy()
        if path:
            self.open_path(path)

    def stop_title(self):
        self.title_text = None
        self.messages = []
        self.label.hide()

    # ------------------------------------------------------------------ overlay text
    def show_text(self, text, seconds=4):
        self.label.set_text(text)
        self.label.show()
        if self._label_id:
            GLib.source_remove(self._label_id)
        self._label_id = GLib.timeout_add(int(seconds * 1000), self._hide_label)

    def _hide_label(self):
        self._label_id = 0
        self.label.hide()
        return False

    def track_changed(self, title):
        if title and self.cfg.get('milkdrop_names', True):
            self.title_text = title
            self.title_until = time.time() + 5
            self.show_text(title, 5)

    # ------------------------------------------------------------------ GL
    def apply_settings(self):
        if not self.eng:
            return
        lib, e, c = self.lib, self.eng, self.cfg
        dur = float(c.get('milkdrop3_duration', 20))
        lib.md3_set_time_between_presets(e, dur if dur > 0 else 0.0, 5.0 if dur > 0 else 0.0)
        lib.md3_set_blend_times(e, 2.7, float(c.get('milkdrop3_blend', 2)))
        try:
            mw, mh = (int(v) for v in str(c.get('milkdrop3_mesh', '48x36')).split('x'))
        except ValueError:
            mw, mh = 48, 36
        lib.md3_set_mesh(e, mw, mh)
        lib.md3_set_fps(e, float(c.get('milkdrop3_fps', 60) or 60))
        lib.md3_set_random_order(e, int(bool(c.get('milkdrop3_random', True))))
        lib.md3_set_locked(e, int(bool(c.get('milkdrop3_locked', False))))
        lib.md3_set_hard_cuts(e, int(bool(c.get('milkdrop3_hardcuts', False))), 2.5, 60.0)
        lib.md3_set_hard_cut_mode(e, int(c.get('milkdrop3_hardcut_mode', 0)))
        lib.md3_set_skip_shader_presets(e, int(bool(c.get('milkdrop3_skip_shader_presets', False))))
        lib.md3_set_pattern_mode(e, int(c.get('milkdrop3_pattern_mode', -2)))
        lib.md3_set_direction_mode(e, int(c.get('milkdrop3_direction', 2)))
        tex = texture_dirs(c)
        lib.md3_set_texture_dirs(e, _b('\n'.join(tex)))
        lib.md3_set_sprite_dirs(e, _b('\n'.join(sprite_dirs(c))))

    def _on_realize(self, area):
        if not self.lib:
            self._fail('MilkDrop 3 is unavailable: %s' % (_lib_error or 'unknown error'))
            return
        self.off = MD.Offscreen()
        if self.off.error:
            self._fail('MilkDrop 3 could not start OpenGL:\n%s' % self.off.error)
            self.off = None
            return
        self.eng = self.lib.md3_create()
        if not self.eng:
            self._fail('MilkDrop 3 could not start: %s' % self.lib.md3_create_error().decode(errors='replace'))
            return
        self.apply_settings()
        if self.presets:
            self._send_playlist(self.presets)
            self._start()
        self.app.engine.pcm_sink = self.audio.push
        self._restart_loop()

    def _restart_loop(self):
        if self._loop_id:
            GLib.source_remove(self._loop_id)
            self._loop_id = 0
        if not self.eng:
            return
        fps = int(self.cfg.get('milkdrop3_fps', 60) or 0)
        # F2: the engine's frame rate (the screen shows what its refresh rate allows)
        interval = 1 if fps <= 0 else max(1, int(round(1000.0 / fps)))
        self._loop_id = GLib.timeout_add(interval, self._on_loop)

    def _on_loop(self):
        if not self.eng:
            self._loop_id = 0
            return False
        self.render_frame()
        return True

    def _fail(self, msg):
        self.error.set_text(msg)
        self.error.show()

    def _on_unrealize(self, area):
        if self.app.engine.pcm_sink == self.audio.push:
            self.app.engine.pcm_sink = None
        if self._loop_id:
            GLib.source_remove(self._loop_id)
            self._loop_id = 0
        if self.off:
            self.off.make_current()
            if self.eng:
                self.lib.md3_destroy(self.eng)
            self.eng = None
            self.surface = None
            self.off.destroy()
            self.off = None

    def _target_size(self):
        sf = self.area.get_scale_factor()
        w, h = self.area.get_allocated_width() * sf, self.area.get_allocated_height() * sf
        q = float(self.cfg.get('milkdrop3_quality', 1.0)) or 1.0
        return max(16, int(w * q)), max(16, int(h * q))

    def _feed_audio(self):
        rate = int(getattr(self.app.engine, 'rate', 0) or 44100)
        if rate != self._rate:
            self._rate = rate
            self.lib.md3_set_sample_rate(self.eng, rate)
        data = self.audio.take()
        if not data or self.app.engine.state != 'playing':
            data = bytes(8 * 735)
        frames = len(data) // 8
        start = max(0, frames - 4096)
        n = frames - start
        buf = (ctypes.c_float * (n * 2)).from_buffer_copy(data, start * 8)
        self.lib.md3_add_pcm(self.eng, buf, n)

    def render_frame(self):
        if not self.eng or not self.off or not self.off.make_current():
            return
        size = self._target_size()
        if size != self.render_size:
            try:
                self.off.resize(*size)
            except RuntimeError as ex:
                self._fail(str(ex))
                return
            self.render_size = size
            stride = cairo.Format.RGB24.stride_for_width(size[0])
            self.buf = bytearray(stride * size[1])
            self.surface = cairo.ImageSurface.create_for_data(self.buf, cairo.FORMAT_RGB24, size[0], size[1], stride)
        self._feed_audio()
        self.off.begin()
        self.lib.md3_render(self.eng, size[0], size[1])
        self.off.read(self.buf)
        self.surface.mark_dirty()
        self.area.queue_draw()
        self._fps_frames += 1
        now = time.time()
        if now - self._fps_t0 >= 0.5:
            self.fps_shown = self._fps_frames / (now - self._fps_t0)
            self._fps_frames = 0
            self._fps_t0 = now
        self._after_frame()

    def _after_frame(self):
        e, lib = self.eng, self.lib
        serial = lib.md3_get_preset_serial(e)
        if serial != self.serial:
            self.serial = serial
            if self.edit_session is not None:
                self.edit_session.preset_changed(serial)
            path = self.current_path()
            if path:
                self.cfg['milkdrop3_last'] = path
            if self.cfg.get('milkdrop_names', True):
                name = self.current_name()
                lock = '\U0001F512 ' if self.cfg.get('milkdrop3_locked') else ''
                st = lib.md3_get_shader_status(e)
                note = '  (shader error: drawn with its default shader)' if st & 10 else ''
                if lib.md3_get_double_shown(e):
                    name = '%s  +  %s  [%s]' % (_s(lib.md3_get_slot_name(e, 1)), name,
                                                _s(lib.md3_pattern_name(lib.md3_get_current_pattern(e))))
                self.show_text('%s%s%s' % (lock, name, note))
        es = lib.md3_get_error_serial(e)
        if es != self.err_serial:
            self.err_serial = es
            print('MilkDrop 3:', _s(lib.md3_get_last_error(e)))
        if self.messages:
            self.messages = [m for m in self.messages if m.alive()]

    def _on_draw(self, area, cr):
        w, h = area.get_allocated_width(), area.get_allocated_height()
        cr.set_source_rgb(0, 0, 0)
        cr.paint()
        if self.surface is not None:
            sw, sh = self.render_size
            cr.save()
            cr.translate(0, h)
            cr.scale(w / float(sw), -h / float(sh))
            cr.set_source_surface(self.surface, 0, 0)
            cr.get_source().set_filter(cairo.FILTER_GOOD if sw != w * area.get_scale_factor() else cairo.FILTER_FAST)
            cr.paint()
            cr.restore()
        self._draw_overlays(cr, w, h)
        return False

    def _draw_overlays(self, cr, w, h):
        for m in self.messages:
            m.draw(cr, w, h)
        if not self.eng:
            return
        lib, e = self.lib, self.eng
        # F4 / F5 / F6: top right corner
        corner = []
        if self.cfg.get('milkdrop3_show_name'):
            n = self.current_name()
            if lib.md3_get_double_shown(e):
                n = '%s + %s' % (_s(lib.md3_get_slot_name(e, 1)), n)
            corner.append(n)
        if self.cfg.get('milkdrop3_show_fps'):
            corner.append('%.1f fps' % self.fps_shown)
        if self.cfg.get('milkdrop3_show_rating'):
            r = int(self.ratings.get(self.current_path(), lib.md3_get_preset_rating(e)))
            corner.append('rating ' + '\u2605' * r + '\u2606' * (5 - r))
        if self.delete_mode:
            corner.append('DELETE MODE: Delete moves the preset to the trash, Esc leaves')
        if self.num_buf:
            corner.append('%s %s_' % (self.num_mode, self.num_buf))
        if corner:
            UI.text_box(cr, corner, w - 10, 10, max(10, min(14, int(h / 45))), align='right', font='Sans', max_w=w * 0.7)
        if self.values_page:
            txt = _s(lib.md3_get_values(e, self.values_page)).rstrip('\n').split('\n')
            head = ['live values (N)' if self.values_page == 1 else 'q variables (N)']
            UI.text_box(cr, head + txt, 10, 10, max(10, min(13, int(h / 50))), colours=[(1, 1, 0.6)])
        if self.plist:
            self.plist.draw(cr, w, h)
        if self.mash:
            self.mash.draw(cr, w, h)
        if self.editmenu:
            self.editmenu.draw(cr, w, h)
        if self.help_on:
            UI.draw_help(cr, w, h)

    # ------------------------------------------------------------------ mouse, drops
    def _mouse(self, x, y, buttons):
        """MilkDrop 3: the mouse over the picture (mouse.x/y/z in equations, mouse in shaders)."""
        if not self.eng:
            return
        aw, ah = max(1, self.area.get_allocated_width()), max(1, self.area.get_allocated_height())
        if x is None:
            self.lib.md3_set_mouse(self.eng, -1.0, -1.0, 0)
        else:
            self.lib.md3_set_mouse(self.eng, min(1.0, max(0.0, x / aw)), min(1.0, max(0.0, y / ah)), buttons)

    def _on_leave(self, w, ev):
        if not self._preset_drag:
            self._mouse(None, None, 0)
        return False

    def _on_button(self, w, ev):
        self.area.grab_focus()
        if ev.type == Gdk.EventType._2BUTTON_PRESS and ev.button == 1:
            self._preset_drag = False
            self._mouse(ev.x, ev.y, 0)
            self.toggle_fullscreen()
            return True
        if ev.type == Gdk.EventType.BUTTON_PRESS and ev.button == 1 and self.eng and \
                self.lib.md3_preset_uses_mouse(self.eng):
            # MilkDrop 3: when the preset uses the mouse, a left-drag goes to the preset
            self._preset_drag = True
            self._mouse(ev.x, ev.y, 1)
            return True
        if ev.type == Gdk.EventType.BUTTON_PRESS and ev.button == 1 and not self.fullscreen_on:
            # left-drag moves the window
            self.begin_move_drag(ev.button, int(ev.x_root), int(ev.y_root), ev.time)
            return True
        if ev.type == Gdk.EventType.BUTTON_PRESS and ev.button == 3:
            self._drag = (ev.x, ev.y)
            return True
        return False

    def _on_button_release(self, w, ev):
        if ev.button == 3:
            self._drag = None
        if ev.button == 1:
            self._preset_drag = False
            self._mouse(ev.x, ev.y, 0)
        return False

    def _on_motion(self, w, ev):
        self._mouse(ev.x, ev.y, 1 if self._preset_drag else 0)
        if self._drag and self.eng:
            aw, ah = max(1, self.area.get_allocated_width()), max(1, self.area.get_allocated_height())
            dx, dy = (ev.x - self._drag[0]) / aw, (ev.y - self._drag[1]) / ah
            self._drag = (ev.x, ev.y)
            # sprite x/y are in 0..1 of the screen height-normalised space: move with the pointer
            self.sprite_prop('move_x', dx * (aw / float(ah)) if aw > ah else dx)
            self.sprite_prop('move_y', dy if aw > ah else dy * (ah / float(aw)))
        return False

    def _on_scroll(self, w, ev):
        d = 0
        if ev.direction == Gdk.ScrollDirection.UP:
            d = 1
        elif ev.direction == Gdk.ScrollDirection.DOWN:
            d = -1
        elif ev.direction == Gdk.ScrollDirection.SMOOTH:
            d = -1 if ev.delta_y > 0 else 1 if ev.delta_y < 0 else 0
        if d and self.eng:
            self.sprite_prop('size', 0.08 * d)
        return True

    def _on_drop(self, w, ctx, x, y, data, info, t):
        from urllib.parse import unquote, urlparse
        for uri in data.get_uris() or []:
            u = urlparse(uri)
            if u.scheme == 'file':
                self.open_path(unquote(u.path))

    # ------------------------------------------------------------------ window
    def toggle_fullscreen(self):
        if self.fullscreen_on:
            self.unfullscreen()
        else:
            self.fullscreen()

    def _on_state(self, w, ev):
        self.fullscreen_on = bool(ev.new_window_state & Gdk.WindowState.FULLSCREEN)
        self.menubar.set_visible(bool(self.cfg.get('milkdrop3_menubar', True)) and not self.fullscreen_on)
        return False

    def _on_configure(self, w, ev):
        if not self.fullscreen_on:
            self.cfg['milkdrop3_size'] = list(self.get_size())
        return False

    def _on_delete(self, w, ev):
        self.app.toggle_milkdrop3()
        return True

    # ------------------------------------------------------------------ keys
    def _keyval(self, ev):
        """The key as MilkDrop 3 sees it: Latin layout (group 0), with Shift applied."""
        km = Gdk.Keymap.get_for_display(Gdk.Display.get_default())
        st = ev.state & Gdk.ModifierType.SHIFT_MASK
        ok, kv, _g, _l, _c = km.translate_keyboard_state(ev.hardware_keycode, st, 0)
        return kv if ok else ev.keyval

    def _on_key(self, w, ev):
        # keys typed into the docked editor belong to it
        p = self.editor_panel
        if p is not None and self.editor_docked:
            f = self.get_focus()
            if f is not None and (f is p or f.is_ancestor(p)):
                return p.handle_key(ev)
        return self.handle_key(self._keyval(ev), ev.state, ev)

    def handle_key(self, k, state, ev=None):
        ctrl = bool(state & Gdk.ModifierType.CONTROL_MASK)
        alt = bool(state & Gdk.ModifierType.MOD1_MASK)
        shift = bool(state & Gdk.ModifierType.SHIFT_MASK)
        K = Gdk
        if self.plist is not None and not ctrl and not alt:
            return self._list_key(k)
        if self.mash is not None and not ctrl and not alt:
            return self._mash_key(k)
        if self.editmenu is not None and not ctrl and not alt:
            if self.editmenu.key(k, shift):
                return True
            if k == K.KEY_Escape:
                self.close_edit_menu()
                return True
        if self.help_on and k == K.KEY_Escape:
            self.help_on = False
            return True
        # Ctrl / Alt combinations
        if alt and k in (K.KEY_Return, K.KEY_KP_Enter):
            self.toggle_fullscreen()
            return True
        if alt and k in (K.KEY_k, K.KEY_K):
            self.app.milkdrop3_settings()
            return True
        if ctrl:
            lk = Gdk.keyval_to_lower(k)
            if lk == K.KEY_e:
                self.toggle_editor()
            elif lk == K.KEY_k:
                self.sprite_kill(2)
            elif lk == K.KEY_t:
                self.stop_title()
            elif k in (K.KEY_Delete, K.KEY_KP_Delete):
                if shift:
                    self.sprite_kill(2)
                else:
                    self.delete_mode = not self.delete_mode
                    self.show_text('Delete mode: press Delete to move the preset to the trash' if self.delete_mode
                                   else 'Delete mode off')
            elif k in (K.KEY_Insert, K.KEY_KP_Insert):
                try:
                    self.cfg.save()
                    self.show_text('Options saved')
                except OSError as ex:
                    self.show_text('Could not save the options: %s' % ex)
            elif k == K.KEY_Right:
                self.app.next_track()
            elif k == K.KEY_Left:
                self.app.prev_track()
            elif k == K.KEY_Up:
                self.app.seek_rel(5)
            elif k == K.KEY_Down:
                self.app.seek_rel(-5)
            else:
                return self.app._on_key(self, ev) if ev is not None else False
            return True
        if alt:
            return self.app._on_key(self, ev) if ev is not None else False
        # digits: sprites / messages
        digits = {getattr(K, 'KEY_%d' % d): d for d in range(10)}
        digits.update({getattr(K, 'KEY_KP_%d' % d): d for d in range(10)})
        if k in digits:
            self.number_typed(digits[k])
            return True
        acts = {
            K.KEY_F1: lambda: setattr(self, 'help_on', not self.help_on),
            K.KEY_F2: self.step_fps, K.KEY_F3: self.step_duration,
            K.KEY_F4: lambda: self._toggle_cfg('milkdrop3_show_name'),
            K.KEY_F5: lambda: self._toggle_cfg('milkdrop3_show_fps'),
            K.KEY_F6: lambda: self._toggle_cfg('milkdrop3_show_rating'),
            K.KEY_F7: self.step_window_mode, K.KEY_F8: self.step_hardcut, K.KEY_F9: self.toggle_double,
            K.KEY_F11: self.step_f11,
            K.KEY_space: lambda: self.next(True), K.KEY_h: lambda: self.next(False), K.KEY_H: lambda: self.next(False),
            K.KEY_BackSpace: self.previous,
            K.KEY_grave: self.toggle_lock, K.KEY_asciitilde: self.toggle_lock, K.KEY_Scroll_Lock: self.toggle_lock,
            K.KEY_r: self.toggle_random, K.KEY_R: self.toggle_random,
            K.KEY_l: self.open_list, K.KEY_L: self.open_list,
            K.KEY_f: self.cycle_list_filter, K.KEY_F: self.cycle_list_filter,
            K.KEY_s: self.save_preset, K.KEY_S: self.save_preset,
            K.KEY_d: self.shader_lock, K.KEY_D: self.shader_lock,
            K.KEY_e: self.playlist_add, K.KEY_E: self.playlist_remove,
            K.KEY_plus: lambda: self.rate(1), K.KEY_KP_Add: lambda: self.rate(1), K.KEY_equal: lambda: self.rate(1),
            K.KEY_minus: lambda: self.rate(-1), K.KEY_KP_Subtract: lambda: self.rate(-1),
            K.KEY_c: lambda: self.colors(False), K.KEY_C: self.colors_back,
            K.KEY_a: lambda: self.mashup(False), K.KEY_A: lambda: self.mash_back(False),
            K.KEY_z: lambda: self.mashup(True), K.KEY_Z: lambda: self.mash_back(True),
            K.KEY_m: self.open_edit_menu,
            K.KEY_M: self.open_mash,
            K.KEY_exclam: lambda: self.random_shader(True), K.KEY_at: lambda: self.random_shader(False),
            K.KEY_p: self.next_pattern, K.KEY_P: self.step_forced,
            K.KEY_semicolon: self.release_forced, K.KEY_colon: self.toggle_reverse,
            K.KEY_u: self.swap_double, K.KEY_U: self.step_direction, K.KEY_o: self.reroll, K.KEY_O: self.reroll,
            K.KEY_b: self.toggle_block, K.KEY_B: self.step_blend_time,
            K.KEY_n: self.step_values, K.KEY_N: self.step_values,
            K.KEY_w: lambda: self.wave(1), K.KEY_W: lambda: self.wave(-1),
            K.KEY_k: self.toggle_num_mode, K.KEY_K: self.toggle_num_mode,
            K.KEY_asterisk: self._cancel_digits, K.KEY_KP_Multiply: self._cancel_digits,
            K.KEY_j: lambda: self.sprite_blend(1), K.KEY_J: lambda: self.sprite_blend(-1),
            K.KEY_g: self.sprite_unblock, K.KEY_G: self.sprite_unblock,
            K.KEY_T: lambda: self.show_text('External programs are not started from Wavedeck'),
        }
        if k in (K.KEY_Delete, K.KEY_KP_Delete):
            if self.delete_mode:
                self.delete_mode = False
                self.delete_current()
            elif shift:
                self.sprite_kill(1)
            else:
                self.sprite_kill(0)
            return True
        if k in acts:
            acts[k]()
            return True
        if k == K.KEY_Escape:
            if self.delete_mode:
                self.delete_mode = False
            elif self.values_page:
                self.values_page = 0
            elif self.fullscreen_on:
                self.unfullscreen()
            else:
                self.app.toggle_milkdrop3()
            return True
        return self.app._on_key(self, ev) if ev is not None else False

    def _toggle_cfg(self, key):
        self.cfg[key] = not self.cfg.get(key, False)

    def _cancel_digits(self):
        self.num_buf = ''
        self.show_text('Digits cancelled', 1.5)

    # preset list (L)
    def open_list(self):
        if not self.presets:
            self.show_text('Still scanning the preset folders...' if self.scanning else 'No presets', 3)
            return
        self.plist = UI.PresetList(self.presets, self.current_path(), int(self.cfg.get('milkdrop3_list_filter', 3)))

    def cycle_list_filter(self):
        if self.plist is None:
            self.open_list()
        if self.plist is not None:
            self.plist.cycle_filter()
            self.cfg['milkdrop3_list_filter'] = self.plist.filt

    def _list_key(self, k):
        K, pl = Gdk, self.plist
        if k == K.KEY_Escape:
            if not pl.clear_search():
                self.plist = None
        elif k in (K.KEY_Return, K.KEY_KP_Enter):
            p = pl.current()
            self.plist = None
            if p:
                self.choose(p, 0.0)
        elif k == K.KEY_space and not pl.search:
            p = pl.current()
            self.plist = None
            if p:
                self.choose(p)
        elif k == K.KEY_Up:
            pl.move(-1)
        elif k == K.KEY_Down:
            pl.move(1)
        elif k == K.KEY_Page_Up:
            pl.move(-20)
        elif k == K.KEY_Page_Down:
            pl.move(20)
        elif k == K.KEY_Home:
            pl.home()
        elif k == K.KEY_End:
            pl.end()
        elif k == K.KEY_BackSpace:
            pl.backspace()
        elif k in (K.KEY_F,) or (k == K.KEY_f and False):
            pl.cycle_filter()
            self.cfg['milkdrop3_list_filter'] = pl.filt
        elif k in (K.KEY_Insert, K.KEY_KP_Insert):
            p = pl.current()
            new = self.rename_preset(p)
            if new:
                self.plist = UI.PresetList(self.presets, new, pl.filt)
        elif k in (K.KEY_Delete, K.KEY_KP_Delete):
            p = pl.current()
            if p and self.delete_current(p):
                pl.all = self.presets
                self.plist = UI.PresetList(self.presets, None, pl.filt)
        elif k == K.KEY_F1:
            self.help_on = not self.help_on
        else:
            ch = Gdk.keyval_to_unicode(k)
            if ch and ch >= 32:
                pl.type_char(chr(ch))
            else:
                return False
        return True

    # ------------------------------------------------------------------ preset editor (phase 5)
    def session(self):
        if self.edit_session is None:
            self.edit_session = ED.EditSession(self)
        s = self.edit_session
        if s.doc is None and self.eng:
            s.load_current()
        return s

    def _lock_for_editing(self):
        # the MilkDrop 3 manual: lock first, or another preset may come and take the changes away
        if not self.cfg.get('milkdrop3_locked', False):
            self.toggle_lock()
            self.show_text('Preset locked for editing (` unlocks it)')

    def open_editor(self, section=None):
        if not self.eng:
            return None
        s = self.session()
        self._lock_for_editing()
        if self.editor_panel is None:
            self.editor_panel = ED.EditorPanel(self, s)
            self.editor_panel.show_all()
        self._place_editor()
        if section:
            self.editor_panel.nb.set_current_page(0)
            self.editor_panel.select_section(section)
        return self.editor_panel

    def _place_editor(self):
        p = self.editor_panel
        par = p.get_parent()
        if self.editor_docked:
            if self.editor_win is not None:
                self.editor_win.hide()
            if par is not self.dock_box:
                if par is not None:
                    par.remove(p)
                self.dock_box.pack_start(p, True, True, 0)
            self.dock_box.set_no_show_all(False)
            self.dock_box.show_all()
            # room for both: a small window grows (within the screen), the picture keeps ~45 %
            w, h = self.get_size()
            scr = self.get_screen()
            sw = scr.get_width() if scr else 1920
            if w < 1300 and not self.fullscreen_on and not self.is_maximized():
                self.resize(min(sw - 40, max(w, 1300)), h)
                w = min(sw - 40, max(w, 1300))
            self.paned.set_position(max(320, int(w * 0.45)))
        else:
            if self.editor_win is None:
                self.editor_win = ED.EditorWindow(self)
            if par is not self.editor_win:
                if par is not None:
                    par.remove(p)
                self.editor_win.add(p)
            self.dock_box.hide()
            self.editor_win.show_all()
            self.editor_win.present()
        p.refresh_all()

    def dock_editor(self, on):
        self.editor_docked = bool(on)
        self.cfg['milkdrop3_editor_docked'] = self.editor_docked
        if self.editor_panel is not None:
            self._place_editor()

    def editor_open(self):
        p = self.editor_panel
        return p is not None and p.get_parent() is not None and p.get_mapped()

    def toggle_editor(self):
        if self.editor_open():
            self.close_editor()
        else:
            self.open_editor()

    def close_editor(self):
        p = self.editor_panel
        if p is None:
            return
        p.commit_code()
        if self.editor_win is not None:
            self.editor_win.hide()
        self.dock_box.hide()
        self.present()
        self.area.grab_focus()
        if self.edit_session and self.edit_session.modified():
            self.show_text('The edited preset is not saved (Ctrl+E opens the editor again)')

    def _destroy_editor(self):
        if self.editor_win is not None:
            self.editor_win.destroy()
            self.editor_win = None
        self.editor_panel = None
        self.edit_session = None

    def open_edit_menu(self):
        if not self.eng:
            return
        self._lock_for_editing()
        self.plist = None
        self.mash = None
        s = self.session()
        if s.foreign:
            # the editor holds another, modified preset: it stays one undo step away
            s.checkpoint()
            s.load_current(keep_undo=True)
        self.editmenu = EM.EditMenu(self, s)

    def close_edit_menu(self):
        self.editmenu = None

    def pick_preset(self, title):
        d = PresetChooser(self, self.presets, self.current_path())
        d.set_title(title)
        path = d.pick()
        return path

    def object_dirs(self, kind):
        """Folders with MilkDrop 3 .wave / .shape files next to the preset folders (read only)."""
        out = []
        for f in preset_folders(self.cfg):
            for c in (os.path.join(os.path.dirname(f.rstrip('/')), kind + 's'), os.path.join(f, kind + 's')):
                if os.path.isdir(c) and c not in out:
                    out.append(c)
        return out

    def preset_saved(self, path):
        if path and path not in self.presets and path.lower().endswith(UI.PRESET_EXT):
            self.presets = sorted(self.presets + [path], key=lambda p: (os.path.basename(p).lower(), p))
            if self.eng and self.using_playlist is None:
                self._send_playlist(self.presets)

    # mash-up menu (M)
    def open_mash(self):
        if not self.presets:
            return
        self.mash = UI.MashMenu(self.presets, self.current_path())

    def _mash_key(self, k):
        K, mm = Gdk, self.mash
        nums = {K.KEY_1: 0, K.KEY_2: 1, K.KEY_3: 2, K.KEY_4: 3, K.KEY_5: 4,
                K.KEY_KP_1: 0, K.KEY_KP_2: 1, K.KEY_KP_3: 2, K.KEY_KP_4: 3, K.KEY_KP_5: 4}
        if k in nums:
            mm.part = nums[k]
        elif k in (K.KEY_Up, K.KEY_Left):
            mm.move(-1)
        elif k in (K.KEY_Down, K.KEY_Right):
            mm.move(1)
        elif k == K.KEY_Page_Up:
            mm.move(-20)
        elif k == K.KEY_Page_Down:
            mm.move(20)
        elif k == K.KEY_h:
            mm.random_part(False)
        elif k == K.KEY_H:
            mm.random_part(True)
        elif k in (K.KEY_Return, K.KEY_KP_Enter):
            self._apply_mash()
        elif k in (K.KEY_s, K.KEY_S):
            self._apply_mash()
            GLib.timeout_add(400, lambda: (self.save_preset(), False)[1])
        elif k == K.KEY_Escape:
            self.mash = None
        else:
            return False
        return True

    def _apply_mash(self):
        paths = self.mash.paths()
        arr = (ctypes.c_char_p * 5)(*[_b(p) if p else None for p in paths])
        if self.eng and any(paths) and self.lib.md3_load_mashup(self.eng, arr):
            self.show_text('Mash-up applied')
        else:
            self.show_text('Choose a preset for at least one part')

    # ------------------------------------------------------------------ menu bar (MilkDrop 3-like)
    def _build_menubar(self):
        bar = Gtk.MenuBar()
        self._checks = []      # (item, getter) refreshed when a menu opens

        def menu(label, parent=None):
            item = Gtk.MenuItem.new_with_mnemonic(label)
            sub = Gtk.Menu()
            item.set_submenu(sub)
            (parent or bar).append(item)
            sub.connect('show', lambda *a: self._sync_menus())
            return sub

        def act(sub, label, fn, key=None):
            item = Gtk.MenuItem.new_with_mnemonic(label)
            if key:
                kv, mods = Gtk.accelerator_parse(key)
                if kv:
                    item.get_child().set_accel(kv, mods)
            item.connect('activate', lambda *a: fn())
            sub.append(item)
            return item

        def check(sub, label, getter, fn, key=None, radio_group=None):
            item = Gtk.CheckMenuItem.new_with_mnemonic(label)
            if radio_group is not None:
                item.set_draw_as_radio(True)
            if key:
                kv, mods = Gtk.accelerator_parse(key)
                if kv:
                    item.get_child().set_accel(kv, mods)

            def on(it):
                if not self._menu_sync:
                    fn()
            item.connect('toggled', on)
            sub.append(item)
            self._checks.append((item, getter))
            return item

        def sep(sub):
            sub.append(Gtk.SeparatorMenuItem())

        e = lambda: self.eng
        L = lambda: self.lib

        # File
        f = menu('_File')
        check(f, '_Lock', lambda: self.cfg.get('milkdrop3_locked', False), self.toggle_lock, 'grave')
        act(f, '_New', self.new_preset)
        act(f, '_Open...', self.open_dialog)
        act(f, '_Choose preset...', self.choose_dialog)
        act(f, 'Preset _list', self.open_list, 'L')
        act(f, '_Save as a new preset', self.save_preset, 'S')
        act(f, '_Favorite', self.favorite)
        act(f, '_Delete', self.delete_current)
        sep(f)
        act(f, '_Edit preset...', self.toggle_editor, '<Control>e')
        act(f, 'Edit _menu (on the picture)', self.open_edit_menu, 'm')
        sep(f)
        act(f, 'E_xit', lambda: self.app.toggle_milkdrop3())

        # Effects
        fx = menu('_Effects')
        b = menu('_Brightness', fx)
        act(b, '_Increase', lambda: self.eng and self.lib.md3_brightness(self.eng, 1))
        act(b, '_Decrease', lambda: self.eng and self.lib.md3_brightness(self.eng, -1))
        s = menu('_Sharpness', fx)
        act(s, '_Increase', lambda: self.eng and self.lib.md3_sharpness(self.eng, 1))
        act(s, '_Decrease', lambda: self.eng and self.lib.md3_sharpness(self.eng, -1))
        c = menu('_Colors', fx)
        act(c, '_Color change', lambda: self.colors(False), 'c')
        act(c, '_Soft color change', lambda: self.colors(True))
        act(c, '_Back to the previous colours', self.colors_back, '<Shift>c')
        sep(c)
        for name in UI.COLOR_EFFECTS:
            check(c, name, (lambda n=name: bool(self.eng) and bool(self.lib.md3_effect_on(self.eng, _b(n)))),
                  (lambda n=name: self.toggle_effect(n)))
        g = menu('_Geometry', fx)
        for label, name in UI.GEOMETRY_EFFECTS:
            check(g, label, (lambda n=name: bool(self.eng) and bool(self.lib.md3_effect_on(self.eng, _b(n)))),
                  (lambda n=name, l=label: self.toggle_effect(n, l)))
        o = menu('_Objects', fx)
        check(o, '_Red dot', lambda: bool(self.eng) and bool(self.lib.md3_effect_on(self.eng, b'RedDot')),
              lambda: self.toggle_effect('RedDot', 'Red dot'))
        sep(fx)
        act(fx, 'Next effect (F11)', self.step_f11, 'F11')
        act(fx, '_Random warp shader', lambda: self.random_shader(True), 'exclam')
        act(fx, 'Random _comp shader', lambda: self.random_shader(False), 'at')
        lk = menu('Shader _lock', fx)
        for i, label in enumerate(['_None', '_Comp shader', '_Warp shader', '_Both']):
            check(lk, label, (lambda i=i: bool(self.eng) and self.lib.md3_get_shader_lock(self.eng) == i),
                  (lambda i=i: self.set_shader_lock(i)), radio_group=1)
        mm = menu('_Mash-up', fx)
        act(mm, '_Mini mash-up', lambda: self.mashup(False), 'a')
        act(mm, '_Deep mash-up', lambda: self.mashup(True), 'z')
        act(mm, 'Mash-up _menu...', self.open_mash, '<Shift>m')
        act(mm, '_Back (mini)', lambda: self.mash_back(False), '<Shift>a')
        act(mm, 'B_ack (deep)', lambda: self.mash_back(True), '<Shift>z')

        # Double preset
        d = menu('_Double')
        check(d, '_Double-preset mode', lambda: bool(self.eng) and bool(self.lib.md3_get_double_mode(self.eng)),
              self.toggle_double, 'F9')
        act(d, '_Next pattern', self.next_pattern, 'p')
        pm = menu('_Pattern', d)
        check(pm, '_Classic (MilkDrop 2 blends)', lambda: int(self.cfg.get('milkdrop3_pattern_mode', -2)) == -2,
              lambda: self.set_pattern_mode(-2), radio_group=2)
        check(pm, '_Random pattern', lambda: int(self.cfg.get('milkdrop3_pattern_mode', -2)) == -1,
              lambda: self.set_pattern_mode(-1), radio_group=2)
        sep(pm)
        for i in range(30):
            nm = _s(self.lib.md3_pattern_name(i)) if self.lib else str(i)
            check(pm, '%d %s' % (i, nm), (lambda i=i: int(self.cfg.get('milkdrop3_pattern_mode', -2)) == i),
                  (lambda i=i: self.set_pattern_mode(i)), radio_group=2)
        check(d, 'Re_verse pattern order', lambda: bool(self.eng) and bool(self.lib.md3_get_reverse_patterns(self.eng)),
              self.toggle_reverse, 'colon')
        act(d, '_Force progress +5%', self.step_forced, '<Shift>p')
        act(d, 'Re_lease progress', self.release_forced, 'semicolon')
        act(d, '_Swap preset 1 and 2', self.swap_double, 'u')
        dm = menu('Di_rection', d)
        for i, label in enumerate(UI.DIRECTION_NAMES):
            check(dm, label, (lambda i=i: bool(self.eng) and self.lib.md3_get_direction_mode(self.eng) == i),
                  (lambda i=i: (self.lib.md3_set_direction_mode(self.eng, i), self.cfg.__setitem__('milkdrop3_direction', i))),
                  radio_group=3)
        act(d, 'New random _values', self.reroll, 'o')
        check(d, '_Block the current preset', lambda: bool(self.eng) and bool(self.lib.md3_get_blocked_slot(self.eng)),
              self.toggle_block, 'b')
        bt = menu('Blend _time', d)
        for v in UI.BLEND_STEPS:
            check(bt, '%g s' % v, (lambda v=v: abs(float(self.cfg.get('milkdrop3_blend', 2)) - v) < 1e-6),
                  (lambda v=v: (self.cfg.__setitem__('milkdrop3_blend', v),
                                self.eng and self.lib.md3_set_blend_times(self.eng, 2.7, float(v)))), radio_group=4)

        # Sprites
        sp = menu('_Sprites')
        lay = menu('_Layers', sp)
        for i, label in enumerate(['Layer 1 (deepest)', 'Layer 2 (after the shapes)', 'Layer 3 (after the waves)',
                                   'Layer 4 (after the waveform)', 'Layer 5 (on top)']):
            act(lay, label, (lambda i=i: self.sprite_prop('layer', i, 'Sprite layer %d' % (i + 1))))
        bm = menu('_Blendmode', sp)
        for i, nm in enumerate(UI.BLEND_NAMES):
            act(bm, '%d %s' % (i, nm), (lambda i=i, nm=nm: self.sprite_prop('blend', i, 'Sprite blend: %s' % nm)))
        op = menu('_Opacity', sp)
        for v in (0.1, 0.25, 0.5, 0.75, 1.0):
            act(op, '%g' % v, (lambda v=v: self.sprite_prop('alpha', v, 'Sprite opacity %g' % v)))
        bu = menu('B_urn', sp)
        act(bu, '_On', lambda: self.sprite_prop('burn', 1, 'Sprite burn on'))
        act(bu, 'O_ff', lambda: self.sprite_prop('burn', 0, 'Sprite burn off'))
        asp = menu('_Aspect', sp)
        pos = menu('_Position', asp)
        act(pos, '_Left', lambda: self.sprite_prop('move_x', -0.05))
        act(pos, '_Right', lambda: self.sprite_prop('move_x', 0.05))
        act(pos, '_Up', lambda: self.sprite_prop('move_y', -0.05))
        act(pos, '_Down', lambda: self.sprite_prop('move_y', 0.05))
        act(pos, '_Centre', lambda: self.sprite_prop('center'))
        sz = menu('_Size', asp)
        act(sz, '_Bigger', lambda: self.sprite_prop('size', 0.2))
        act(sz, '_Smaller', lambda: self.sprite_prop('size', -0.2))
        act(sz, '_Reset', lambda: self.sprite_prop('size_reset'))
        rp = menu('R_epeat', asp)
        for v in (1, 2, 3, 4):
            act(rp, '%dx' % v, (lambda v=v: self.sprite_prop('repeat', v)))
        mv = menu('_Movement', sp)
        act(mv, 'Rotate _right', lambda: (self.sprite_prop('rot', 1), self.sprite_prop('speed', 0.3)))
        act(mv, 'Rotate _left', lambda: (self.sprite_prop('rot', 2), self.sprite_prop('speed', 0.3)))
        act(mv, '_Faster', lambda: self.sprite_prop('speed', 0.2))
        act(mv, '_Slower', lambda: self.sprite_prop('speed', -0.2))
        act(mv, 'R_eset', lambda: self.sprite_prop('rot_reset'))
        ef = menu('_Effects', sp)
        for i, label in enumerate(['_None', '_Zoom', '_Beats', '_Cercles', 'Alpha _1', 'Alpha _2', 'Alpha _3']):
            act(ef, label, (lambda i=i: self.sprite_prop('fx', i)))
        sep(sp)
        act(sp, '_Choose sprite (unblock)', self.sprite_unblock, 'g')
        act(sp, 'S_et sprite', self.sprite_set)
        act(sp, 'Loa_d sprite...', self.sprite_load_dialog)
        act(sp, '_Kill sprite', lambda: self.sprite_kill(0), 'Delete')
        act(sp, 'Kill _all sprites', lambda: self.sprite_kill(2), '<Control>k')
        check(sp, '_Number keys show messages', lambda: self.num_mode == 'message', self.toggle_num_mode, 'k')

        # Playlist
        pl = menu('_Playlist')
        act(pl, '_Load playlist...', self.load_playlist)
        act(pl, '_Stop playlist', self.stop_playlist)
        sep(pl)
        act(pl, '_Add this preset', self.playlist_add, 'e')
        act(pl, '_Remove the last added', self.playlist_remove, '<Shift>e')
        act(pl, 'Open my _playlist', lambda: self.load_playlist(self.playlist.path))

        # Options
        op2 = menu('_Options')
        fpsm = menu('Maximum _FPS (F2)', op2)
        for v in UI.FPS_STEPS:
            check(fpsm, '%s' % (v or 'unlimited'), (lambda v=v: int(self.cfg.get('milkdrop3_fps', 60) or 0) == v),
                  (lambda v=v: (self.cfg.__setitem__('milkdrop3_fps', v), self._restart_loop())), radio_group=5)
        dur = menu('_Time between presets (F3)', op2)
        for v in UI.DURATION_STEPS:
            check(dur, '%s' % ('%d s' % v if v else 'unlimited'), (lambda v=v: int(self.cfg.get('milkdrop3_duration', 20)) == v),
                  (lambda v=v: (self.cfg.__setitem__('milkdrop3_duration', v), self.apply_settings())), radio_group=6)
        hc = menu('_Hard cuts (F8)', op2)
        for v in range(8):
            check(hc, 'hardcut%d' % v if v else 'off', (lambda v=v: int(self.cfg.get('milkdrop3_hardcut_mode', 0)) == v),
                  (lambda v=v: self.set_hardcut(v)), radio_group=7)
        win = menu('_Window (F7)', op2)
        for i, label in enumerate(UI.WINDOW_MODES):
            check(win, label, (lambda i=i: int(self.cfg.get('milkdrop3_window_mode', 0)) == i),
                  (lambda i=i: (self.cfg.__setitem__('milkdrop3_window_mode', i), self._apply_window_mode())), radio_group=8)
        sep(op2)
        check(op2, 'Show preset _name', lambda: bool(self.cfg.get('milkdrop3_show_name')),
              lambda: self._toggle_cfg('milkdrop3_show_name'), 'F4')
        check(op2, 'Show _FPS', lambda: bool(self.cfg.get('milkdrop3_show_fps')),
              lambda: self._toggle_cfg('milkdrop3_show_fps'), 'F5')
        check(op2, 'Show _rating', lambda: bool(self.cfg.get('milkdrop3_show_rating')),
              lambda: self._toggle_cfg('milkdrop3_show_rating'), 'F6')
        check(op2, 'Random _order', lambda: bool(self.cfg.get('milkdrop3_random', True)), self.toggle_random, 'r')
        act(op2, 'Live _values', self.step_values, 'n')
        act(op2, 'Next _waveform', lambda: self.wave(1), 'w')
        act(op2, '_Fullscreen', self.toggle_fullscreen, '<Alt>Return')
        check(op2, 'Show the _menu bar', lambda: bool(self.cfg.get('milkdrop3_menubar', True)), self._toggle_menubar)
        sep(op2)
        act(op2, '_Settings...', lambda: self.app.milkdrop3_settings(), '<Alt>k')
        act(op2, 'S_ave settings', lambda: (self.cfg.save(), self.show_text('Options saved')), '<Control>Insert')

        # Help
        h = menu('_Help')
        act(h, '_Keys', lambda: setattr(self, 'help_on', not self.help_on), 'F1')
        act(h, '_About MilkDrop 3 in Wavedeck', self._about)
        return bar

    def _toggle_menubar(self):
        self.cfg['milkdrop3_menubar'] = not self.cfg.get('milkdrop3_menubar', True)
        self.menubar.set_visible(bool(self.cfg['milkdrop3_menubar']) and not self.fullscreen_on)
        if not self.cfg['milkdrop3_menubar']:
            self.show_text('Menu bar hidden (show it again in the MilkDrop 3 settings, Alt+K)')

    def _sync_menus(self):
        self._menu_sync = True
        try:
            for item, getter in self._checks:
                try:
                    item.set_active(bool(getter()))
                except Exception:
                    pass
        finally:
            self._menu_sync = False

    def _about(self):
        d = Gtk.MessageDialog(transient_for=self, modal=True, message_type=Gtk.MessageType.INFO,
                              buttons=Gtk.ButtonsType.OK, text='MilkDrop 3 in Wavedeck')
        d.format_secondary_text('libmilkdrop3 %s\nWavedeck\'s own Linux engine, ported from the BSD-licensed '
                                'MilkDrop 3 sources (Nullsoft, Maxim Volskiy and contributors). '
                                'MilkDrop 3 features re-implemented from the MilkDrop 3 manual.' % (version() or '?'))
        d.run()
        d.destroy()


class PresetChooser(Gtk.Dialog):
    """Type-ahead search over the whole preset list.  Built for 100 000+ presets: matching runs
    on plain Python strings and the list view is filled in steps from an idle handler."""

    CHUNK = 4000

    def __init__(self, parent, presets, current=None):
        super().__init__(title='Choose MilkDrop 3 preset', transient_for=parent, modal=True)
        self.set_default_size(640, 560)
        self.add_button('_Close', Gtk.ResponseType.CLOSE)
        self.add_button('_Load', Gtk.ResponseType.OK)
        self.set_default_response(Gtk.ResponseType.OK)
        box = self.get_content_area()
        box.set_spacing(6)
        box.set_border_width(8)
        self.ent = Gtk.SearchEntry(activates_default=True)
        self.ent.set_placeholder_text('type words of the preset name or folder')
        box.pack_start(self.ent, False, False, 0)
        self.count = Gtk.Label(xalign=0)
        self.count.get_style_context().add_class('dim-label')
        box.pack_start(self.count, False, False, 0)
        self.presets = presets
        self.names = [os.path.splitext(os.path.basename(p))[0] for p in presets]
        self.keys = [p.lower() for p in presets]
        self.store = Gtk.ListStore(str, int)
        self.tv = Gtk.TreeView(model=self.store, headers_visible=False, fixed_height_mode=True)
        col = Gtk.TreeViewColumn('', Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END), text=0)
        col.set_sizing(Gtk.TreeViewColumnSizing.FIXED)
        col.set_expand(True)
        self.tv.append_column(col)
        self.tv.set_tooltip_column(-1)
        self.tv.connect('row-activated', lambda *a: self.response(Gtk.ResponseType.OK))
        sw = Gtk.ScrolledWindow()
        sw.add(self.tv)
        box.pack_start(sw, True, True, 0)
        self.path_label = Gtk.Label(xalign=0, ellipsize=Pango.EllipsizeMode.MIDDLE)
        self.path_label.get_style_context().add_class('dim-label')
        box.pack_start(self.path_label, False, False, 0)
        self.tv.get_selection().connect('changed', self._sel_changed)
        self._pending = 0
        self._fill_id = 0
        self._matches = []
        self._fill_pos = 0
        self._select = None
        self.ent.connect('search-changed', self._changed)
        self.ent.connect('key-press-event', self._keys)
        self.connect('destroy', self._stop_fill)
        self.show_all()
        if current in presets:
            self._select = presets.index(current)
        self._refilter()

    def _stop_fill(self, *a):
        if self._fill_id:
            GLib.source_remove(self._fill_id)
            self._fill_id = 0
        if self._pending:
            GLib.source_remove(self._pending)
            self._pending = 0

    def _changed(self, *a):
        if self._pending:
            GLib.source_remove(self._pending)
        self._pending = GLib.timeout_add(180, self._refilter)

    def _refilter(self):
        self._pending = 0
        words = self.ent.get_text().lower().split()
        if words:
            keys = self.keys
            self._matches = [i for i in range(len(keys)) if all(w in keys[i] for w in words)]
        else:
            self._matches = range(len(self.presets))
        if self._fill_id:
            GLib.source_remove(self._fill_id)
        self.tv.set_model(None)
        self.store.clear()
        self.tv.set_model(self.store)
        self._fill_pos = 0
        self._fill_step()
        if len(self._matches) > self._fill_pos:
            self._fill_id = GLib.idle_add(self._fill_step)
        if words and len(self._matches):
            self.tv.set_cursor(Gtk.TreePath(0))
        return False

    def _fill_step(self):
        m = self._matches
        end = min(len(m), self._fill_pos + self.CHUNK)
        names, append = self.names, self.store.append
        for k in range(self._fill_pos, end):
            i = m[k]
            append([names[i], i])
        self._fill_pos = end
        self.count.set_text('%d of %d presets%s' % (len(m), len(self.presets),
                                                    '' if end >= len(m) else '  (listing...)'))
        if self._select is not None and isinstance(m, range) and self._select < end:
            path = Gtk.TreePath(self._select)
            self.tv.set_cursor(path)
            self.tv.scroll_to_cell(path, None, True, 0.5, 0)
            self._select = None
        if end >= len(m):
            self._fill_id = 0
            return False
        return True

    def _sel_changed(self, sel):
        model, it = sel.get_selected()
        self.path_label.set_text(self.presets[model[it][1]] if it else '')

    def _keys(self, w, ev):
        if ev.keyval in (Gdk.KEY_Down, Gdk.KEY_Up, Gdk.KEY_Page_Down, Gdk.KEY_Page_Up):
            self.tv.grab_focus()
            return self.tv.event(ev)
        return False

    def pick(self):
        r = self.run()
        model, it = self.tv.get_selection().get_selected()
        path = self.presets[model[it][1]] if it and r == Gtk.ResponseType.OK else None
        self.destroy()
        return path


def settings_dialog(app):
    """MilkDrop 3 settings. Returns (changed, folders_changed)."""
    cfg = app.cfg
    d = Gtk.Dialog(title='MilkDrop 3 settings', transient_for=app.milkdrop3 or app.win, modal=True)
    d.add_button('_Cancel', Gtk.ResponseType.CANCEL)
    d.add_button('_OK', Gtk.ResponseType.OK)
    d.set_default_response(Gtk.ResponseType.OK)
    box = d.get_content_area()
    box.set_border_width(12)
    box.set_spacing(8)

    box.pack_start(Gtk.Label(label='Preset folders (searched with all their subfolders):', xalign=0), False, False, 0)
    store = Gtk.ListStore(str)
    v = cfg.get('milkdrop3_presets') or []
    for p in ([v] if isinstance(v, str) and v else (v if isinstance(v, list) else [])):
        store.append([p])
    tv = Gtk.TreeView(model=store, headers_visible=False)
    tv.append_column(Gtk.TreeViewColumn('', Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.MIDDLE), text=0))
    sw = Gtk.ScrolledWindow(min_content_height=110)
    sw.set_shadow_type(Gtk.ShadowType.IN)
    sw.add(tv)
    box.pack_start(sw, True, True, 0)
    hb = Gtk.Box(spacing=6)
    add_b = Gtk.Button(label='_Add folder...', use_underline=True)
    rem_b = Gtk.Button(label='_Remove', use_underline=True)
    hint = Gtk.Label(xalign=0)
    hint.set_markup('<small>Empty list: the MilkDrop 2 viewer\'s preset folder.</small>')
    hint.get_style_context().add_class('dim-label')
    hb.pack_start(add_b, False, False, 0)
    hb.pack_start(rem_b, False, False, 0)
    hb.pack_start(hint, True, True, 6)
    box.pack_start(hb, False, False, 0)

    def on_add(b):
        fc = Gtk.FileChooserDialog(title='Add a preset folder', transient_for=d,
                                   action=Gtk.FileChooserAction.SELECT_FOLDER)
        fc.add_buttons('_Cancel', Gtk.ResponseType.CANCEL, '_Add', Gtk.ResponseType.OK)
        fc.set_select_multiple(True)
        if fc.run() == Gtk.ResponseType.OK:
            have = [r[0] for r in store]
            for f in fc.get_filenames():
                if f not in have:
                    store.append([f])
        fc.destroy()

    def on_rem(b):
        model, it = tv.get_selection().get_selected()
        if it:
            model.remove(it)
    add_b.connect('clicked', on_add)
    rem_b.connect('clicked', on_rem)

    grid = Gtk.Grid(column_spacing=12, row_spacing=8)
    box.pack_start(grid, False, False, 4)
    row = [0]

    def add(label, widget):
        grid.attach(Gtk.Label(label=label, xalign=1), 0, row[0], 1, 1)
        grid.attach(widget, 1, row[0], 1, 1)
        row[0] += 1

    tex = Gtk.FileChooserButton(title='Texture folder', action=Gtk.FileChooserAction.SELECT_FOLDER)
    tv0 = cfg.get('milkdrop3_textures') or []
    tv0 = [tv0] if isinstance(tv0, str) else tv0
    if tv0 and os.path.isdir(tv0[0]):
        tex.set_filename(tv0[0])
    add('Texture folder (optional)', tex)
    dur = Gtk.ComboBoxText()
    for val in (0, 10, 15, 20, 30, 45, 60, 120):
        dur.append(str(val), 'never (stay on a preset)' if val == 0 else '%d seconds' % val)
    cur = int(cfg.get('milkdrop3_duration', 20))
    dur.set_active_id(str(cur) if cur in (0, 10, 15, 20, 30, 45, 60, 120) else '20')
    add('Change preset every', dur)
    mesh = Gtk.ComboBoxText()
    for m in MESH_SIZES:
        mesh.append(m, m)
    mesh.set_active_id(cfg.get('milkdrop3_mesh', '48x36') if cfg.get('milkdrop3_mesh', '48x36') in MESH_SIZES else '48x36')
    add('Mesh size (detail)', mesh)
    rnd = Gtk.CheckButton(label='Random order', active=bool(cfg.get('milkdrop3_random', True)))
    add('', rnd)
    hard = Gtk.CheckButton(label='Hard cuts on loud beats', active=bool(cfg.get('milkdrop3_hardcuts', False)))
    add('', hard)
    skip = Gtk.CheckButton(label='Skip presets with pixel shaders',
                           active=bool(cfg.get('milkdrop3_skip_shader_presets', False)))
    add('', skip)
    blend = Gtk.ComboBoxText()
    blend.append('-2', 'classic MilkDrop 2 blends')
    blend.append('-1', 'a random MilkDrop 3 pattern')
    lib = _load_library()
    for i in range(30):
        blend.append(str(i), 'pattern %d: %s' % (i, _s(lib.md3_pattern_name(i)) if lib else i))
    blend.set_active_id(str(int(cfg.get('milkdrop3_pattern_mode', -2))))
    add('Soft blends use', blend)
    hcm = Gtk.ComboBoxText()
    hcm.append('0', 'off')
    for i in range(1, 8):
        hcm.append(str(i), 'hardcut%d' % i)
    hcm.set_active_id(str(int(cfg.get('milkdrop3_hardcut_mode', 0))))
    add('Automatic cuts on the music (F8)', hcm)
    spr = Gtk.FileChooserButton(title='Sprite folder', action=Gtk.FileChooserAction.SELECT_FOLDER)
    sv0 = cfg.get('milkdrop3_sprite_dirs') or []
    if sv0 and os.path.isdir(sv0[0]):
        spr.set_filename(sv0[0])
    add('Sprite pictures folder (optional)', spr)
    mbar = Gtk.CheckButton(label='Show the menu bar', active=bool(cfg.get('milkdrop3_menubar', True)))
    add('', mbar)
    info2 = Gtk.Label(xalign=0)
    info2.set_markup('<small>Saved presets, favourites, playlists and ratings: %s\nsprites.ini / messages.ini: next to a '
                     'preset folder, or in %s</small>' % (GLib.markup_escape_text(UI.data_dir()),
                                                         GLib.markup_escape_text(UI.config_dir())))
    info2.get_style_context().add_class('dim-label')
    box.pack_start(info2, False, False, 0)
    ver = version()
    if ver:
        info = Gtk.Label(xalign=0)
        info.set_markup('<small>libmilkdrop3 %s - Wavedeck\'s own port of the BSD MilkDrop 3 sources.</small>' %
                        GLib.markup_escape_text(ver))
        info.get_style_context().add_class('dim-label')
        box.pack_start(info, False, False, 0)
    d.show_all()
    r = d.run()
    changed = folders_changed = False
    if r == Gtk.ResponseType.OK:
        old = preset_folders(cfg)
        cfg['milkdrop3_presets'] = [row_[0] for row_ in store]
        t = tex.get_filename() or ''
        cfg['milkdrop3_textures'] = [t] if t else []
        cfg['milkdrop3_duration'] = int(dur.get_active_id())
        cfg['milkdrop3_mesh'] = mesh.get_active_id()
        cfg['milkdrop3_random'] = rnd.get_active()
        cfg['milkdrop3_hardcuts'] = hard.get_active()
        cfg['milkdrop3_skip_shader_presets'] = skip.get_active()
        cfg['milkdrop3_pattern_mode'] = int(blend.get_active_id() or -2)
        cfg['milkdrop3_hardcut_mode'] = int(hcm.get_active_id() or 0)
        s = spr.get_filename() or ''
        cfg['milkdrop3_sprite_dirs'] = [s] if s else []
        cfg['milkdrop3_menubar'] = mbar.get_active()
        if app.milkdrop3:
            app.milkdrop3.menubar.set_visible(mbar.get_active() and not app.milkdrop3.fullscreen_on)
        changed = True
        folders_changed = preset_folders(cfg) != old
    d.destroy()
    return changed, folders_changed
