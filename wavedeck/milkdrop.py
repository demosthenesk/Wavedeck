"""MilkDrop visualizer window.

Presets are rendered by libprojectM 4 (LGPL-2.1), which ships inside the Wavedeck AppImage, so
nothing has to be installed. The library is loaded with ctypes and draws into an OpenGL context of
our own (EGL, offscreen); each frame is read back and painted on a Gtk.DrawingArea.
"""
import collections
import ctypes
import os
import random
import threading
import time

import cairo
import gi
gi.require_version('Gtk', '3.0')
gi.require_version('Gdk', '3.0')
from gi.repository import Gtk, Gdk, GLib, Pango

HERE = os.path.dirname(os.path.abspath(__file__))
SAMPLE_PRESETS = os.path.join(HERE, 'data', 'milkdrop', 'presets')
PRESET_EXT = ('.milk', '.prjm')
MESH_SIZES = ['32x24', '48x32', '64x48', '96x72', '128x96']
PRESET_COLLECTION_URL = 'https://archive.org/details/Milkdrop252kPresetCollection.7z'
DURATIONS = [10, 15, 20, 30, 60, 0]          # 0 = never switch by itself

_lib = None
_lib_error = None


def _load_library():
    global _lib, _lib_error
    if _lib is not None or _lib_error is not None:
        return _lib
    cands = []
    if os.environ.get('WAVEDECK_PROJECTM_LIB'):
        cands.append(os.environ['WAVEDECK_PROJECTM_LIB'])
    appdir = os.environ.get('APPDIR')
    if appdir:
        cands.append(os.path.join(appdir, 'usr', 'lib', 'x86_64-linux-gnu', 'libprojectM-4.so.4'))
    cands += [os.path.join(HERE, 'lib', 'libprojectM-4.so.4'), 'libprojectM-4.so.4', 'libprojectM-4.so']
    for c in cands:
        try:
            lib = ctypes.CDLL(c)
            break
        except OSError:
            continue
    else:
        _lib_error = 'libprojectM-4 was not found'
        return None
    vp, cp, b, d, sz, f = (ctypes.c_void_p, ctypes.c_char_p, ctypes.c_bool, ctypes.c_double,
                           ctypes.c_size_t, ctypes.c_float)
    sig = {
        'projectm_create': ([], vp),
        'projectm_destroy': ([vp], None),
        'projectm_load_preset_file': ([vp, cp, b], None),
        'projectm_pcm_add_float': ([vp, ctypes.POINTER(f), ctypes.c_uint, ctypes.c_int], None),
        'projectm_pcm_get_max_samples': ([], ctypes.c_uint),
        'projectm_opengl_render_frame': ([vp], None),
        'projectm_set_window_size': ([vp, sz, sz], None),
        'projectm_set_texture_search_paths': ([vp, ctypes.POINTER(cp), sz], None),
        'projectm_set_preset_duration': ([vp, d], None),
        'projectm_set_soft_cut_duration': ([vp, d], None),
        'projectm_set_hard_cut_enabled': ([vp, b], None),
        'projectm_set_hard_cut_duration': ([vp, d], None),
        'projectm_set_beat_sensitivity': ([vp, f], None),
        'projectm_set_mesh_size': ([vp, sz, sz], None),
        'projectm_set_fps': ([vp, ctypes.c_int32], None),
        'projectm_set_aspect_correction': ([vp, b], None),
        'projectm_set_preset_locked': ([vp, b], None),
        'projectm_set_preset_switch_requested_event_callback': ([vp, vp, vp], None),
        'projectm_set_preset_switch_failed_event_callback': ([vp, vp, vp], None),
        'projectm_get_version_string': ([], vp),
        'projectm_free_string': ([vp], None),
    }
    try:
        for name, (args, res) in sig.items():
            fn = getattr(lib, name)
            fn.argtypes = args
            fn.restype = res
    except AttributeError as ex:
        _lib_error = 'libprojectM-4 is too old: %s' % ex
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
    if not lib:
        return None
    p = lib.projectm_get_version_string()
    s = ctypes.cast(p, ctypes.c_char_p).value.decode() if p else '?'
    if p:
        lib.projectm_free_string(p)
    return s


class Offscreen:
    """An OpenGL 3.3 core context of our own (EGL, no window) with one framebuffer to read back.

    Keeping projectM out of GTK's GL makes it independent of the toolkit's GL state and of the
    windowing system (X11 or Wayland). The finished frame is copied into a cairo image.
    """
    PLATFORM_SURFACELESS_MESA = 0x31DD
    OPENGL_API = 0x30A2

    def __init__(self):
        self.error = None
        self.egl = self.gl = None
        self.dpy = self.ctx = self.surf = None
        self.fbo = ctypes.c_uint(0)
        self.rbo = ctypes.c_uint(0)
        self.w = self.h = 0
        try:
            self._load()
            self._create()
        except Exception as ex:        # pragma: no cover - reported in the window
            self.error = str(ex)

    def _load(self):
        self.egl = ctypes.CDLL('libEGL.so.1')
        for name in ('libOpenGL.so.0', 'libGL.so.1'):
            try:
                self.gl = ctypes.CDLL(name)
                break
            except OSError:
                continue
        if self.gl is None:
            raise RuntimeError('no OpenGL library found')
        e, g = self.egl, self.gl
        vp, u, i = ctypes.c_void_p, ctypes.c_uint, ctypes.c_int
        pi = ctypes.POINTER(ctypes.c_int)
        for lib, sig in ((e, {
                'eglGetProcAddress': ([ctypes.c_char_p], vp), 'eglGetDisplay': ([vp], vp),
                'eglInitialize': ([vp, pi, pi], u), 'eglBindAPI': ([u], u),
                'eglChooseConfig': ([vp, pi, ctypes.POINTER(vp), i, pi], u),
                'eglCreateContext': ([vp, vp, vp, pi], vp), 'eglCreatePbufferSurface': ([vp, vp, pi], vp),
                'eglMakeCurrent': ([vp, vp, vp, vp], u), 'eglDestroyContext': ([vp, vp], u),
                'eglDestroySurface': ([vp, vp], u), 'eglTerminate': ([vp], u), 'eglGetError': ([], i)}),
                (g, {
                'glGenFramebuffers': ([i, ctypes.POINTER(u)], None), 'glBindFramebuffer': ([u, u], None),
                'glDeleteFramebuffers': ([i, ctypes.POINTER(u)], None),
                'glGenRenderbuffers': ([i, ctypes.POINTER(u)], None), 'glBindRenderbuffer': ([u, u], None),
                'glDeleteRenderbuffers': ([i, ctypes.POINTER(u)], None),
                'glRenderbufferStorage': ([u, u, i, i], None),
                'glFramebufferRenderbuffer': ([u, u, u, u], None), 'glCheckFramebufferStatus': ([u], u),
                'glReadPixels': ([i, i, i, i, u, u, vp], None), 'glPixelStorei': ([u, i], None),
                'glViewport': ([i, i, i, i], None), 'glClearColor': ([ctypes.c_float] * 4, None),
                'glClear': ([u], None), 'glGetString': ([u], ctypes.c_char_p)})):
            for name, (args, res) in sig.items():
                f = getattr(lib, name)
                f.argtypes = args
                f.restype = res

    def _create(self):
        e = self.egl
        A = lambda *v: (ctypes.c_int * (len(v) + 1))(*v, 0x3038)       # EGL_NONE terminated
        dpy = None
        gpd = e.eglGetProcAddress(b'eglGetPlatformDisplayEXT')
        if gpd:
            fn = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p)(gpd)
            dpy = fn(self.PLATFORM_SURFACELESS_MESA, None, None)
            if dpy and not e.eglInitialize(dpy, None, None):
                dpy = None
        pbuffer = False
        if not dpy:                       # e.g. the NVIDIA driver: default display + 1x1 pbuffer
            dpy = e.eglGetDisplay(None)
            if not dpy or not e.eglInitialize(dpy, None, None):
                raise RuntimeError('EGL could not be initialised')
            pbuffer = True
        self.dpy = dpy
        if not e.eglBindAPI(self.OPENGL_API):
            raise RuntimeError('EGL has no desktop OpenGL')
        cfg = ctypes.c_void_p()
        n = ctypes.c_int(0)
        attrs = A(0x3040, 0x0008, 0x3033, 0x0001 if pbuffer else 0, 0x3024, 8, 0x3023, 8, 0x3022, 8)
        if not e.eglChooseConfig(dpy, attrs, ctypes.byref(cfg), 1, ctypes.byref(n)) or n.value < 1:
            if pbuffer:
                raise RuntimeError('no suitable EGL configuration')
            cfg = ctypes.c_void_p()
        ctx = e.eglCreateContext(dpy, cfg, None, A(0x3098, 3, 0x30FB, 3, 0x30FD, 0x1))
        if not ctx:
            raise RuntimeError('OpenGL 3.3 core is not available (EGL error 0x%x)' % e.eglGetError())
        self.ctx = ctx
        if pbuffer:
            self.surf = e.eglCreatePbufferSurface(dpy, cfg, A(0x3057, 1, 0x3056, 1))
        if not self.make_current():
            raise RuntimeError('could not activate the OpenGL context')
        self.renderer = (self.gl.glGetString(0x1F01) or b'?').decode(errors='replace')

    def make_current(self):
        return bool(self.ctx) and bool(self.egl.eglMakeCurrent(self.dpy, self.surf, self.surf, self.ctx))

    def resize(self, w, h):
        g = self.gl
        if self.fbo.value:
            g.glDeleteFramebuffers(1, ctypes.byref(self.fbo))
            g.glDeleteRenderbuffers(1, ctypes.byref(self.rbo))
        g.glGenFramebuffers(1, ctypes.byref(self.fbo))
        g.glGenRenderbuffers(1, ctypes.byref(self.rbo))
        g.glBindRenderbuffer(0x8D41, self.rbo)                     # GL_RENDERBUFFER
        g.glRenderbufferStorage(0x8D41, 0x8058, w, h)              # GL_RGBA8
        g.glBindFramebuffer(0x8D40, self.fbo)                      # GL_FRAMEBUFFER
        g.glFramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, self.rbo)   # COLOR_ATTACHMENT0
        if g.glCheckFramebufferStatus(0x8D40) != 0x8CD5:          # GL_FRAMEBUFFER_COMPLETE
            raise RuntimeError('framebuffer incomplete')
        self.w, self.h = w, h

    def begin(self):
        g = self.gl
        g.glBindFramebuffer(0x8D40, self.fbo)
        g.glViewport(0, 0, self.w, self.h)

    def read(self, buf):
        """Copy the frame (bottom-up rows, BGRA bytes = cairo RGB24) into the writable buffer."""
        g = self.gl
        g.glBindFramebuffer(0x8CA8, self.fbo)                      # GL_READ_FRAMEBUFFER
        g.glPixelStorei(0x0D05, 4)                                 # GL_PACK_ALIGNMENT
        ptr = (ctypes.c_char * len(buf)).from_buffer(buf)
        g.glReadPixels(0, 0, self.w, self.h, 0x80E1, 0x1401, ctypes.addressof(ptr))   # BGRA, UNSIGNED_BYTE
        del ptr

    def destroy(self):
        e = self.egl
        if self.ctx:
            self.make_current()
            if self.fbo.value:
                self.gl.glDeleteFramebuffers(1, ctypes.byref(self.fbo))
                self.gl.glDeleteRenderbuffers(1, ctypes.byref(self.rbo))
            e.eglMakeCurrent(self.dpy, None, None, None)
            if self.surf:
                e.eglDestroySurface(self.dpy, self.surf)
            e.eglDestroyContext(self.dpy, self.ctx)
            self.ctx = None


SWITCH_REQ = ctypes.CFUNCTYPE(None, ctypes.c_bool, ctypes.c_void_p)
SWITCH_FAIL = ctypes.CFUNCTYPE(None, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_void_p)


def preset_folder(cfg):
    p = cfg.get('milkdrop_presets') or ''
    return p if p and os.path.isdir(p) else SAMPLE_PRESETS


def texture_paths(cfg):
    folder = preset_folder(cfg)
    out = []
    for p in (cfg.get('milkdrop_textures') or '', os.path.join(os.path.dirname(folder), 'textures'),
              os.path.join(folder, 'textures'), folder):
        if p and os.path.isdir(p) and p not in out:
            out.append(p)
    return out


def scan_presets(folder):
    items = []
    for root, dirs, files in os.walk(folder, followlinks=True):
        dirs[:] = [d for d in dirs if not d.startswith('.')]
        for f in files:
            if f.lower().endswith(PRESET_EXT):
                items.append(os.path.join(root, f))
    items.sort(key=lambda p: os.path.relpath(p, folder).lower())
    return items


def preset_name(path):
    return os.path.splitext(os.path.basename(path))[0]


class AudioBuffer:
    """Interleaved stereo float32 frames pushed by the GStreamer streaming thread."""

    def __init__(self, max_frames=16384):
        self.lock = threading.Lock()
        self.chunks = collections.deque()
        self.frames = 0
        self.max_frames = max_frames

    def push(self, data):
        n = len(data) // 8
        if not n:
            return
        with self.lock:
            self.chunks.append(data[:n * 8])
            self.frames += n
            while self.frames > self.max_frames and len(self.chunks) > 1:
                self.frames -= len(self.chunks.popleft()) // 8

    def take(self):
        with self.lock:
            if not self.chunks:
                return b''
            data = b''.join(self.chunks)
            self.chunks.clear()
            self.frames = 0
        return data


CSS = b"""
.wd-md-label { color: #ffffff; background-color: rgba(0,0,0,0.55); padding: 6px 10px; border-radius: 4px;
               font-weight: bold; }
.wd-md-help  { color: #ffffff; background-color: rgba(0,0,0,0.72); padding: 14px 18px; border-radius: 6px;
               font-family: monospace; }
.wd-md-error { color: #ffb000; font-weight: bold; }
"""
HELP = """MilkDrop keys
  N / Space      next preset (blend)
  H              next preset (hard cut)
  P / Backspace  previous preset
  R              random / in order
  L / ScrollLock lock current preset
  F / Alt+Enter  fullscreen (or double-click)
  Ctrl+K         choose preset...
  Alt+K          settings...
  F1             this help
  Esc            leave fullscreen / close
  Z X C V B      Wavedeck playback keys"""


class MilkDropWindow(Gtk.Window):
    def __init__(self, app):
        super().__init__(title='Wavedeck MilkDrop')
        self.app = app
        self.cfg = app.cfg
        self.lib = _load_library()
        self.off = None
        self.pm = None
        self.buf = None
        self.surface = None
        self.render_size = (0, 0)
        self.presets = []
        self.index = -1
        self.history = []
        self.audio = AudioBuffer()
        self.pending_switch = None      # 'soft' / 'hard'
        self.failed = 0
        self.fullscreen_on = False
        self.last_size = (0, 0)
        self.last_frame = 0.0
        self._tick_id = 0
        self._label_id = 0
        self._cb_req = SWITCH_REQ(self._on_switch_requested)
        self._cb_fail = SWITCH_FAIL(self._on_switch_failed)

        prov = Gtk.CssProvider()
        prov.load_from_data(CSS)
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), prov,
                                                 Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
        w, h = self.cfg.get('milkdrop_size') or (720, 450)
        self.set_default_size(int(w), int(h))
        icon = os.path.join(HERE, 'data', 'wavedeck.svg')
        if os.path.exists(icon):
            try:
                self.set_icon_from_file(icon)
            except GLib.Error:
                pass

        overlay = Gtk.Overlay()
        self.area = Gtk.DrawingArea()
        self.area.set_can_focus(True)
        self.area.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.area.connect('realize', self._on_realize)
        self.area.connect('unrealize', self._on_unrealize)
        self.area.connect('draw', self._on_draw)
        self.area.connect('button-press-event', self._on_button)
        overlay.add(self.area)

        self.label = Gtk.Label(halign=Gtk.Align.START, valign=Gtk.Align.END, margin=14)
        self.label.get_style_context().add_class('wd-md-label')
        self.label.set_ellipsize(Pango.EllipsizeMode.END)
        self.label.set_no_show_all(True)
        overlay.add_overlay(self.label)
        overlay.set_overlay_pass_through(self.label, True)

        self.help = Gtk.Label(label=HELP, halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER, xalign=0)
        self.help.get_style_context().add_class('wd-md-help')
        self.help.set_no_show_all(True)
        overlay.add_overlay(self.help)
        overlay.set_overlay_pass_through(self.help, True)

        self.error = Gtk.Label(halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER, wrap=True)
        self.error.get_style_context().add_class('wd-md-error')
        self.error.set_no_show_all(True)
        overlay.add_overlay(self.error)

        self.add(overlay)
        self.connect('key-press-event', self._on_key)
        self.connect('window-state-event', self._on_state)
        self.connect('configure-event', self._on_configure)
        self.connect('delete-event', self._on_delete)
        self.load_presets()
        self.show_all()
        self.area.grab_focus()

    # ------------------------------------------------------------------ presets
    def load_presets(self, rescan=False):
        folder = preset_folder(self.cfg)
        self.folder = folder

        def work():
            items = scan_presets(folder)
            GLib.idle_add(self._presets_ready, folder, items)
        threading.Thread(target=work, daemon=True).start()

    def _presets_ready(self, folder, items):
        if folder != self.folder:
            return False
        self.presets = items
        self.history = []
        last = self.cfg.get('milkdrop_last')
        self.index = -1
        if last in items:
            self.index = items.index(last)
        if self.pm:
            if self.index >= 0:
                self._load(self.index, smooth=False, remember=True)
            else:
                self.next(smooth=False)
        if not items:
            self.show_text('No MilkDrop presets in %s' % folder, 6)
        return False

    def _load(self, idx, smooth=True, remember=True):
        if not self.pm or not self.presets:
            return
        idx %= len(self.presets)
        if remember and self.index >= 0 and self.index != idx:
            self.history.append(self.index)
            del self.history[:-200]
        self.index = idx
        path = self.presets[idx]
        self.cfg['milkdrop_last'] = path
        self.lib.projectm_load_preset_file(self.pm, path.encode('utf-8', 'surrogateescape'), bool(smooth))
        if self.cfg.get('milkdrop_names', True):
            self.show_text('%s%s' % ('\U0001F512 ' if self.cfg.get('milkdrop_locked') else '', preset_name(path)))

    def next(self, smooth=True):
        if not self.presets:
            return
        if self.cfg.get('milkdrop_random', True) and len(self.presets) > 1:
            idx = self.index
            while idx == self.index:
                idx = random.randrange(len(self.presets))
        else:
            idx = self.index + 1
        self._load(idx, smooth)

    def previous(self):
        if self.history:
            self._load(self.history.pop(), smooth=False, remember=False)
        elif self.presets:
            self._load(self.index - 1, smooth=False, remember=False)

    def choose(self, path):
        if path in self.presets:
            self._load(self.presets.index(path), smooth=True)

    def toggle_random(self):
        self.cfg['milkdrop_random'] = not self.cfg.get('milkdrop_random', True)
        self.show_text('Random presets: %s' % ('on' if self.cfg['milkdrop_random'] else 'off (in order)'))

    def toggle_lock(self):
        self.cfg['milkdrop_locked'] = not self.cfg.get('milkdrop_locked', False)
        if self.pm:
            self.lib.projectm_set_preset_locked(self.pm, self.cfg['milkdrop_locked'])
        self.show_text('Preset %s' % ('locked' if self.cfg['milkdrop_locked'] else 'unlocked'))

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
            self.show_text(title, 5)

    # ------------------------------------------------------------------ settings
    def apply_settings(self):
        if not self.pm:
            return
        lib, pm, c = self.lib, self.pm, self.cfg
        dur = float(c.get('milkdrop_duration', 20))
        lib.projectm_set_preset_duration(pm, dur if dur > 0 else 1e9)
        lib.projectm_set_soft_cut_duration(pm, float(c.get('milkdrop_softcut', 3.0)))
        lib.projectm_set_hard_cut_enabled(pm, bool(c.get('milkdrop_hardcuts', False)))
        lib.projectm_set_hard_cut_duration(pm, 20.0)
        lib.projectm_set_beat_sensitivity(pm, 1.0)
        try:
            mw, mh = (int(v) for v in str(c.get('milkdrop_mesh', '64x48')).split('x'))
        except ValueError:
            mw, mh = 64, 48
        lib.projectm_set_mesh_size(pm, mw, mh)
        lib.projectm_set_fps(pm, int(c.get('milkdrop_fps', 60)) or 60)
        lib.projectm_set_aspect_correction(pm, True)
        lib.projectm_set_preset_locked(pm, bool(c.get('milkdrop_locked', False)))
        paths = [p.encode('utf-8', 'surrogateescape') for p in texture_paths(c)]
        arr = (ctypes.c_char_p * max(1, len(paths)))(*paths)
        lib.projectm_set_texture_search_paths(pm, arr, len(paths))

    def settings_changed(self, folder_changed=False):
        self.apply_settings()
        if folder_changed:
            self.load_presets()

    # ------------------------------------------------------------------ GL
    def _on_realize(self, area):
        if not self.lib:
            self._fail('MilkDrop is unavailable: %s' % (_lib_error or 'unknown error'))
            return
        self.off = Offscreen()
        if self.off.error:
            self._fail('MilkDrop could not start OpenGL:\n%s' % self.off.error)
            self.off = None
            return
        self.pm = self.lib.projectm_create()
        if not self.pm:
            self._fail('MilkDrop could not start (projectM failed to initialise OpenGL).')
            return
        self.lib.projectm_set_preset_switch_requested_event_callback(
            self.pm, ctypes.cast(self._cb_req, ctypes.c_void_p), None)
        self.lib.projectm_set_preset_switch_failed_event_callback(
            self.pm, ctypes.cast(self._cb_fail, ctypes.c_void_p), None)
        self.apply_settings()
        if self.presets:
            if self.index >= 0:
                self._load(self.index, smooth=False)
            else:
                self.next(smooth=False)
        self.app.engine.pcm_sink = self.audio.push
        self._tick_id = area.add_tick_callback(self._on_tick)

    def _fail(self, msg):
        self.error.set_text(msg)
        self.error.show()

    def _on_unrealize(self, area):
        if self.app.engine.pcm_sink == self.audio.push:
            self.app.engine.pcm_sink = None
        if self._tick_id:
            area.remove_tick_callback(self._tick_id)
            self._tick_id = 0
        if self.off:
            self.off.make_current()
            if self.pm:
                self.lib.projectm_destroy(self.pm)
            self.pm = None
            self.surface = None
            self.off.destroy()
            self.off = None

    def _target_size(self):
        sf = self.area.get_scale_factor()
        w, h = self.area.get_allocated_width() * sf, self.area.get_allocated_height() * sf
        q = float(self.cfg.get('milkdrop_quality', 1.0)) or 1.0
        return max(16, int(w * q)), max(16, int(h * q))

    def _on_tick(self, widget, clock):
        fps = int(self.cfg.get('milkdrop_fps', 60)) or 0
        now = clock.get_frame_time() / 1e6
        if fps <= 0 or now - self.last_frame >= 1.0 / fps - 0.002:
            self.last_frame = now
            self.render_frame()
        return True

    def _feed_audio(self):
        data = self.audio.take()
        playing = self.app.engine.state == 'playing'
        if not data or not playing:
            data = bytes(8 * 512)
        frames = len(data) // 8
        maxs = self.lib.projectm_pcm_get_max_samples() or 2048
        start = max(0, frames - 4 * maxs)          # never fall behind by more than a few blocks
        while start < frames:
            n = min(maxs, frames - start)
            buf = (ctypes.c_float * (n * 2)).from_buffer_copy(data, start * 8)
            self.lib.projectm_pcm_add_float(self.pm, buf, n, 2)
            start += n

    def render_frame(self):
        if not self.pm or not self.off or not self.off.make_current():
            return
        size = self._target_size()
        if size != self.render_size:
            try:
                self.off.resize(*size)
            except RuntimeError as ex:
                self._fail(str(ex))
                return
            self.render_size = size
            self.lib.projectm_set_window_size(self.pm, size[0], size[1])
            stride = cairo.Format.RGB24.stride_for_width(size[0])
            self.buf = bytearray(stride * size[1])
            self.surface = cairo.ImageSurface.create_for_data(self.buf, cairo.FORMAT_RGB24, size[0], size[1], stride)
        self._feed_audio()
        self.off.begin()
        self.lib.projectm_opengl_render_frame(self.pm)
        self.off.read(self.buf)
        self.surface.mark_dirty()
        self.area.queue_draw()
        if self.pending_switch:
            kind, self.pending_switch = self.pending_switch, None
            self.next(smooth=(kind == 'soft'))

    def _on_draw(self, area, cr):
        w, h = area.get_allocated_width(), area.get_allocated_height()
        cr.set_source_rgb(0, 0, 0)
        cr.paint()
        if self.surface is None:
            return False
        sw, sh = self.render_size
        cr.save()
        cr.translate(0, h)
        cr.scale(w / float(sw), -h / float(sh))      # GL rows are bottom-up
        cr.set_source_surface(self.surface, 0, 0)
        cr.get_source().set_filter(cairo.FILTER_GOOD if sw != w * area.get_scale_factor() else cairo.FILTER_FAST)
        cr.paint()
        cr.restore()
        return False

    def _on_switch_requested(self, is_hard_cut, user_data):
        # called by projectM from inside render_frame: switch after the frame
        if not self.cfg.get('milkdrop_locked', False):
            self.pending_switch = 'hard' if is_hard_cut else 'soft'

    def _on_switch_failed(self, filename, message, user_data):
        self.failed += 1
        if self.failed < 20:
            self.pending_switch = 'hard'
        GLib.timeout_add(2000, self._reset_failed)

    def _reset_failed(self):
        self.failed = 0
        return False

    # ------------------------------------------------------------------ input
    def _on_button(self, w, ev):
        self.area.grab_focus()
        if ev.type == Gdk.EventType._2BUTTON_PRESS and ev.button == 1:
            self.toggle_fullscreen()
            return True
        if ev.button == 3 and ev.type == Gdk.EventType.BUTTON_PRESS:
            self.app.popup_menu('milkdrop', ev)
            return True
        return False

    def toggle_fullscreen(self):
        if self.fullscreen_on:
            self.unfullscreen()
        else:
            self.fullscreen()

    def _on_state(self, w, ev):
        self.fullscreen_on = bool(ev.new_window_state & Gdk.WindowState.FULLSCREEN)
        return False

    def _on_configure(self, w, ev):
        if not self.fullscreen_on:
            self.cfg['milkdrop_size'] = list(self.get_size())
        return False

    def _on_key(self, w, ev):
        k = Gdk.keyval_to_lower(ev.keyval)
        mods = ev.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.SHIFT_MASK)
        km = Gdk.Keymap.get_for_display(Gdk.Display.get_default())
        ok, base, _g, _l, _c = km.translate_keyboard_state(ev.hardware_keycode, 0, 0)
        if ok:
            k = Gdk.keyval_to_lower(base)
        if mods == 0:
            if k in (Gdk.KEY_n, Gdk.KEY_space):
                self.next(smooth=True)
                return True
            if k == Gdk.KEY_h:
                self.next(smooth=False)
                return True
            if k in (Gdk.KEY_p, Gdk.KEY_BackSpace):
                self.previous()
                return True
            if k == Gdk.KEY_r:
                self.toggle_random()
                return True
            if k in (Gdk.KEY_l, Gdk.KEY_Scroll_Lock):
                self.toggle_lock()
                return True
            if k == Gdk.KEY_f:
                self.toggle_fullscreen()
                return True
            if k == Gdk.KEY_F1:
                self.help.set_visible(not self.help.get_visible())
                return True
            if k == Gdk.KEY_Escape:
                if self.fullscreen_on:
                    self.unfullscreen()
                elif self.help.get_visible():
                    self.help.hide()
                else:
                    self.app.toggle_milkdrop()
                return True
        if mods == Gdk.ModifierType.MOD1_MASK and k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            self.toggle_fullscreen()
            return True
        # everything else (Z X C V B, Ctrl+K, Alt+K, ...) goes to the player
        return self.app._on_key(w, ev)

    def _on_delete(self, w, ev):
        self.app.toggle_milkdrop()
        return True


class ChoosePresetDialog(Gtk.Dialog):
    """Type-ahead search over the whole preset list (tens of thousands of entries)."""

    def __init__(self, parent, presets, folder, current=None):
        super().__init__(title='Choose MilkDrop preset', transient_for=parent, modal=True)
        self.set_default_size(560, 520)
        self.add_button('_Close', Gtk.ResponseType.CLOSE)
        self.add_button('_Load', Gtk.ResponseType.OK)
        self.set_default_response(Gtk.ResponseType.OK)
        box = self.get_content_area()
        box.set_spacing(6)
        box.set_border_width(8)
        self.ent = Gtk.SearchEntry(activates_default=True)
        box.pack_start(self.ent, False, False, 0)
        self.count = Gtk.Label(xalign=0)
        self.count.get_style_context().add_class('dim-label')
        box.pack_start(self.count, False, False, 0)
        self.store = Gtk.ListStore(str, str, str)
        for p in presets:
            rel = os.path.relpath(p, folder)
            self.store.append([preset_name(p), p, rel.lower()])
        self.total = len(presets)
        self.filter = self.store.filter_new()
        self.words = []
        self.filter.set_visible_func(self._visible)
        tv = Gtk.TreeView(model=self.filter, headers_visible=False, fixed_height_mode=True)
        col = Gtk.TreeViewColumn('', Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END), text=0)
        col.set_sizing(Gtk.TreeViewColumnSizing.FIXED)
        col.set_expand(True)
        tv.append_column(col)
        tv.connect('row-activated', lambda *a: self.response(Gtk.ResponseType.OK))
        self.tv = tv
        sw = Gtk.ScrolledWindow()
        sw.add(tv)
        box.pack_start(sw, True, True, 0)
        self._pending = 0
        self.ent.connect('search-changed', self._changed)
        self.ent.connect('key-press-event', self._keys)
        self.show_all()
        self._refilter()
        if current and current in presets:
            i = presets.index(current)
            path = self.filter.convert_child_path_to_path(Gtk.TreePath(i))
            if path:
                self.tv.set_cursor(path)
                self.tv.scroll_to_cell(path, None, True, 0.5, 0)

    def _visible(self, model, it, data=None):
        if not self.words:
            return True
        s = model[it][2]
        return all(w in s for w in self.words)

    def _changed(self, *a):
        if self._pending:
            GLib.source_remove(self._pending)
        self._pending = GLib.timeout_add(150, self._refilter)

    def _refilter(self):
        self._pending = 0
        self.words = self.ent.get_text().lower().split()
        self.filter.refilter()
        n = len(self.filter)
        self.count.set_text('%d of %d presets' % (n, self.total))
        if n and self.words:
            self.tv.set_cursor(Gtk.TreePath(0))
        return False

    def _keys(self, w, ev):
        if ev.keyval in (Gdk.KEY_Down, Gdk.KEY_Up, Gdk.KEY_Page_Down, Gdk.KEY_Page_Up):
            self.tv.grab_focus()
            return self.tv.event(ev)
        return False

    def pick(self):
        r = self.run()
        model, it = self.tv.get_selection().get_selected()
        path = model[it][1] if it and r == Gtk.ResponseType.OK else None
        self.destroy()
        return path


def settings_dialog(app):
    """MilkDrop settings. Returns (changed, folder_changed)."""
    cfg = app.cfg
    d = Gtk.Dialog(title='MilkDrop settings', transient_for=app.milkdrop or app.win, modal=True)
    d.add_button('_Cancel', Gtk.ResponseType.CANCEL)
    d.add_button('_OK', Gtk.ResponseType.OK)
    d.set_default_response(Gtk.ResponseType.OK)
    box = d.get_content_area()
    box.set_border_width(12)
    grid = Gtk.Grid(column_spacing=12, row_spacing=8)
    box.add(grid)
    row = [0]

    def add(label, widget):
        grid.attach(Gtk.Label(label=label, xalign=1), 0, row[0], 1, 1)
        grid.attach(widget, 1, row[0], 1, 1)
        row[0] += 1

    def folder_button(current, title):
        b = Gtk.FileChooserButton(title=title, action=Gtk.FileChooserAction.SELECT_FOLDER)
        b.set_width_chars(36)
        if current and os.path.isdir(current):
            b.set_filename(current)
        return b

    pres = folder_button(preset_folder(cfg), 'Preset folder')
    add('Preset folder', pres)
    sample = Gtk.Button(label='Use the bundled sample presets')
    add('', sample)
    sample.connect('clicked', lambda b: pres.set_filename(SAMPLE_PRESETS))
    get_more = Gtk.LinkButton.new_with_label(PRESET_COLLECTION_URL,
                                             'Get more presets: the MilkDrop 2 collection on archive.org')
    get_more.set_halign(Gtk.Align.START)
    get_more.set_tooltip_text(PRESET_COLLECTION_URL + '\nUnpack it and choose its presets folder above.')
    add('', get_more)
    tex = folder_button(cfg.get('milkdrop_textures') or '', 'Texture folder')
    add('Texture folder (optional)', tex)
    dur = Gtk.ComboBoxText()
    for v in DURATIONS:
        dur.append(str(v), 'never (stay on a preset)' if v == 0 else '%d seconds' % v)
    dur.set_active_id(str(int(cfg.get('milkdrop_duration', 20))) if int(cfg.get('milkdrop_duration', 20)) in DURATIONS
                      else '20')
    add('Change preset every', dur)
    soft = Gtk.SpinButton.new_with_range(0.0, 10.0, 0.5)
    soft.set_value(float(cfg.get('milkdrop_softcut', 3.0)))
    add('Blend time (s)', soft)
    mesh = Gtk.ComboBoxText()
    for m in MESH_SIZES:
        mesh.append(m, m)
    mesh.set_active_id(cfg.get('milkdrop_mesh', '64x48') if cfg.get('milkdrop_mesh', '64x48') in MESH_SIZES else '64x48')
    add('Mesh size (detail)', mesh)
    fps = Gtk.ComboBoxText()
    for v, lab in ((30, '30 fps'), (60, '60 fps'), (0, 'unlimited')):
        fps.append(str(v), lab)
    fps.set_active_id(str(int(cfg.get('milkdrop_fps', 60))) if int(cfg.get('milkdrop_fps', 60)) in (30, 60, 0) else '60')
    add('Frame rate', fps)
    qual = Gtk.ComboBoxText()
    for v, lab in ((1.0, 'full (sharpest)'), (0.75, '75% (faster)'), (0.5, '50% (fastest)')):
        qual.append(str(v), lab)
    q = float(cfg.get('milkdrop_quality', 1.0))
    qual.set_active_id(str(q) if q in (1.0, 0.75, 0.5) else '1.0')
    add('Render resolution', qual)
    rnd = Gtk.CheckButton(label='Random order', active=bool(cfg.get('milkdrop_random', True)))
    add('', rnd)
    hard = Gtk.CheckButton(label='Hard cuts on loud beats', active=bool(cfg.get('milkdrop_hardcuts', False)))
    add('', hard)
    names = Gtk.CheckButton(label='Show preset and song names', active=bool(cfg.get('milkdrop_names', True)))
    add('', names)
    ver = version()
    if ver:
        info = Gtk.Label(xalign=0)
        info.set_markup('<small>Rendering by libprojectM %s (LGPL-2.1), bundled with Wavedeck.</small>' %
                        GLib.markup_escape_text(ver))
        info.get_style_context().add_class('dim-label')
        grid.attach(info, 0, row[0], 2, 1)
    d.show_all()
    r = d.run()
    changed = folder_changed = False
    if r == Gtk.ResponseType.OK:
        old = preset_folder(cfg)
        newp = pres.get_filename() or ''
        cfg['milkdrop_presets'] = '' if (not newp or os.path.realpath(newp) == os.path.realpath(SAMPLE_PRESETS)) else newp
        cfg['milkdrop_textures'] = tex.get_filename() or ''
        cfg['milkdrop_duration'] = int(dur.get_active_id())
        cfg['milkdrop_softcut'] = soft.get_value()
        cfg['milkdrop_mesh'] = mesh.get_active_id()
        cfg['milkdrop_fps'] = int(fps.get_active_id())
        cfg['milkdrop_quality'] = float(qual.get_active_id())
        cfg['milkdrop_random'] = rnd.get_active()
        cfg['milkdrop_hardcuts'] = hard.get_active()
        cfg['milkdrop_names'] = names.get_active()
        changed = True
        folder_changed = preset_folder(cfg) != old
    d.destroy()
    return changed, folder_changed
