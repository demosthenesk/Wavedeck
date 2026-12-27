"""GStreamer playback engine: playbin + 10-band EQ, preamp, balance, spectrum, scope."""
import array
import os
import math
import re

import gi
gi.require_version('Gst', '1.0')
gi.require_version('GstAudio', '1.0')
from gi.repository import Gst, GstAudio, GLib, GObject

Gst.init(None)

EQ_FREQS = [60, 170, 310, 600, 1000, 3000, 6000, 12000, 14000, 16000]
EQ_LABELS = ['60', '170', '310', '600', '1K', '3K', '6K', '12K', '14K', '16K']
SPECTRUM_BANDS = 256
_MAG_RE = re.compile(r'magnitude=\(float\)\{([^}]*)\}')


def _bandwidths(freqs):
    out = []
    for i, f in enumerate(freqs):
        lo = math.sqrt(freqs[i - 1] * f) if i > 0 else f / math.sqrt(freqs[1] / freqs[0])
        hi = math.sqrt(freqs[i + 1] * f) if i < len(freqs) - 1 else f * math.sqrt(freqs[-1] / freqs[-2])
        out.append(max(hi - lo, 20.0))
    return out


def _make(factory, name=None):
    el = Gst.ElementFactory.make(factory, name)
    if el is None:
        raise RuntimeError('Missing GStreamer element "%s" (install gstreamer1.0-plugins-good)' % factory)
    return el


class Engine(GObject.Object):
    __gsignals__ = {
        'state': (GObject.SignalFlags.RUN_FIRST, None, (str,)),
        'track-started': (GObject.SignalFlags.RUN_FIRST, None, ()),
        'eos': (GObject.SignalFlags.RUN_FIRST, None, ()),
        'error': (GObject.SignalFlags.RUN_FIRST, None, (str,)),
        'tags': (GObject.SignalFlags.RUN_FIRST, None, (object,)),
        'buffering': (GObject.SignalFlags.RUN_FIRST, None, (int,)),
    }

    def __init__(self):
        super().__init__()
        self.pb = _make('playbin', 'wavedeck-player')
        self.pb.set_property('flags', 0x02 | 0x10)       # audio + soft-volume, no video/subs
        try:
            self.pb.set_property('video-sink', _make('fakesink'))
        except Exception:
            pass

        sink_desc = os.environ.get('WAVEDECK_AUDIOSINK')
        if sink_desc:
            self.pb.set_property('audio-sink', Gst.parse_bin_from_description(sink_desc, True))

        b = Gst.Bin.new('wd-filter')
        self.conv_in = _make('audioconvert')
        caps = _make('capsfilter')
        caps.set_property('caps', Gst.Caps.from_string('audio/x-raw,format=F32LE,channels=2'))
        self.eq = _make('equalizer-nbands')
        self.eq.set_property('num-bands', len(EQ_FREQS))
        for i, (f, bw) in enumerate(zip(EQ_FREQS, _bandwidths(EQ_FREQS))):
            band = self.eq.get_child_by_index(i)
            band.set_property('freq', float(f))
            band.set_property('bandwidth', float(bw))
            band.set_property('gain', 0.0)
        self.amp = _make('audioamplify')
        self.amp.set_property('amplification', 1.0)
        self.pan = _make('audiopanorama')
        self.spec = _make('spectrum')
        self.spec.set_property('bands', SPECTRUM_BANDS)
        self.spec.set_property('threshold', -80)
        self.spec.set_property('interval', 33 * Gst.MSECOND)
        self.spec.set_property('post-messages', True)
        self.spec.set_property('message-phase', False)
        conv_out = _make('audioconvert')
        for el in (self.conv_in, caps, self.eq, self.amp, self.pan, self.spec, conv_out):
            b.add(el)
        self.conv_in.link(caps)
        caps.link(self.eq)
        self.eq.link(self.amp)
        self.amp.link(self.pan)
        self.pan.link(self.spec)
        self.spec.link(conv_out)
        b.add_pad(Gst.GhostPad.new('sink', self.conv_in.get_static_pad('sink')))
        b.add_pad(Gst.GhostPad.new('src', conv_out.get_static_pad('src')))
        self.pb.set_property('audio-filter', b)

        self.spec.get_static_pad('src').add_probe(Gst.PadProbeType.BUFFER, self._scope_probe)

        bus = self.pb.get_bus()
        bus.add_signal_watch()
        bus.connect('message', self._on_message)
        self.pb.connect('about-to-finish', self._about_to_finish)

        self.state = 'stopped'
        self.uri = None
        self.spectrum = [-80.0] * SPECTRUM_BANDS
        self.scope = [0.0] * 128
        self.next_uri_cb = None        # called from streaming thread -> uri or None
        self.pcm_sink = None           # callable(bytes of interleaved stereo float32), streaming thread
        self.gapless_pending = False
        self.tags = {}
        self.rate = 0
        self.channels = 0
        self._volume = 0.8
        self._vol_scale = 1.0
        self._fade_id = 0
        self._eq_enabled = True
        self._eq_gains = [0.0] * len(EQ_FREQS)
        self._preamp = 0.0
        self._buffering = False
        self._want_playing = False

    # ---------------------------------------------------------------- transport
    def load(self, uri):
        self._cancel_fade()
        self.pb.set_state(Gst.State.READY)
        self.uri = uri
        self.tags = {}
        self.rate = self.channels = 0
        self.gapless_pending = False
        self.pb.set_property('uri', uri)

    def play(self):
        if not self.uri:
            return
        self._want_playing = True
        self.pb.set_state(Gst.State.PLAYING)

    def pause(self):
        self._want_playing = False
        self.pb.set_state(Gst.State.PAUSED)

    def stop(self):
        self._cancel_fade()
        self._want_playing = False
        self.pb.set_state(Gst.State.READY)
        self.spectrum = [-80.0] * SPECTRUM_BANDS
        self.scope = [0.0] * len(self.scope)
        self._set_state('stopped')

    def fade_stop(self, seconds=2.0):
        if self.state != 'playing':
            self.stop()
            return
        self._cancel_fade()
        steps = max(1, int(seconds * 1000 / 40))
        cnt = [0]

        def tick():
            cnt[0] += 1
            self._vol_scale = max(0.0, 1.0 - cnt[0] / float(steps))
            self._apply_volume()
            if cnt[0] >= steps:
                self._fade_id = 0
                self.stop()
                self._vol_scale = 1.0
                self._apply_volume()
                return False
            return True
        self._fade_id = GLib.timeout_add(40, tick)

    def _cancel_fade(self):
        if self._fade_id:
            GLib.source_remove(self._fade_id)
            self._fade_id = 0
        if self._vol_scale != 1.0:
            self._vol_scale = 1.0
            self._apply_volume()

    def position(self):
        ok, pos = self.pb.query_position(Gst.Format.TIME)
        return pos / Gst.SECOND if ok and pos >= 0 else 0.0

    def duration(self):
        ok, dur = self.pb.query_duration(Gst.Format.TIME)
        return dur / Gst.SECOND if ok and dur > 0 else 0.0

    def seekable(self):
        q = Gst.Query.new_seeking(Gst.Format.TIME)
        if self.pb.query(q):
            return q.parse_seeking()[1]
        return False

    def seek(self, seconds):
        if self.state == 'stopped':
            return
        seconds = max(0.0, seconds)
        d = self.duration()
        if d:
            seconds = min(seconds, max(0.0, d - 0.2))
        self.pb.seek_simple(Gst.Format.TIME, Gst.SeekFlags.FLUSH | Gst.SeekFlags.ACCURATE,
                            int(seconds * Gst.SECOND))

    # ---------------------------------------------------------------- audio fx
    def set_volume(self, v):
        self._volume = min(1.0, max(0.0, v))
        self._apply_volume()

    def _apply_volume(self):
        self.pb.set_volume(GstAudio.StreamVolumeFormat.CUBIC, self._volume * self._vol_scale)

    def set_balance(self, b):
        self.pan.set_property('panorama', min(1.0, max(-1.0, b)))

    def set_eq(self, enabled, preamp, gains):
        self._eq_enabled = enabled
        self._preamp = preamp
        self._eq_gains = list(gains)
        for i, g in enumerate(self._eq_gains):
            self.eq.get_child_by_index(i).set_property('gain', float(g) if enabled else 0.0)
        self.amp.set_property('amplification', 10 ** ((preamp if enabled else 0.0) / 20.0))

    # ---------------------------------------------------------------- internals
    def _set_state(self, s):
        if s != self.state:
            self.state = s
            self.emit('state', s)

    def _about_to_finish(self, pb):
        # streaming thread
        uri = self.next_uri_cb() if self.next_uri_cb else None
        if uri:
            self.uri = uri
            self.gapless_pending = True
            pb.set_property('uri', uri)

    def _scope_probe(self, pad, info):
        buf = info.get_buffer()
        if buf is None:
            return Gst.PadProbeReturn.OK
        ok, mi = buf.map(Gst.MapFlags.READ)
        if ok:
            try:
                sink = self.pcm_sink
                if sink is not None:
                    sink(bytes(mi.data))       # whole buffer for the MilkDrop visualizer
                n = min(len(mi.data), 8 * 512)
                a = array.array('f')
                a.frombytes(bytes(mi.data[:n - (n % 8)]))
            finally:
                buf.unmap(mi)
            frames = len(a) // 2
            if frames >= 16:
                cnt = len(self.scope)
                step = frames / float(cnt)
                self.scope = [(a[int(i * step) * 2] + a[int(i * step) * 2 + 1]) * 0.5 for i in range(cnt)]
        return Gst.PadProbeReturn.OK

    def _read_caps(self):
        pad = self.conv_in.get_static_pad('sink')
        caps = pad.get_current_caps() if pad else None
        if caps and caps.get_size():
            s = caps.get_structure(0)
            ok, r = s.get_int('rate')
            if ok:
                self.rate = r
            ok, c = s.get_int('channels')
            if ok:
                self.channels = c
        return False

    def _on_message(self, bus, msg):
        t = msg.type
        if t == Gst.MessageType.ELEMENT and msg.src is self.spec:
            m = _MAG_RE.search(msg.get_structure().to_string())
            if m:
                try:
                    self.spectrum = [float(v) for v in m.group(1).split(',')]
                except ValueError:
                    pass
        elif t == Gst.MessageType.STATE_CHANGED and msg.src is self.pb:
            old, new, pending = msg.parse_state_changed()
            if new == Gst.State.PLAYING:
                self._set_state('playing')
                GLib.timeout_add(150, self._read_caps)
            elif new == Gst.State.PAUSED and pending == Gst.State.VOID_PENDING and not self._want_playing:
                self._set_state('paused')
            elif new in (Gst.State.READY, Gst.State.NULL):
                self._set_state('stopped')
        elif t == Gst.MessageType.STREAM_START:
            GLib.timeout_add(150, self._read_caps)
            self.emit('track-started')
            self.gapless_pending = False
        elif t == Gst.MessageType.TAG:
            tl = msg.parse_tag()
            changed = {}
            for key in ('title', 'artist', 'album', 'organization', 'bitrate', 'nominal-bitrate',
                        'audio-codec', 'genre'):
                if key in ('bitrate', 'nominal-bitrate'):
                    ok, v = tl.get_uint(key)
                else:
                    ok, v = tl.get_string(key)
                if ok and v:
                    changed[key] = v
            if changed:
                self.tags.update(changed)
                self.emit('tags', changed)
        elif t == Gst.MessageType.BUFFERING:
            pct = msg.parse_buffering()
            self.emit('buffering', pct)
            if pct < 100 and self._want_playing and not self._buffering:
                self._buffering = True
                self.pb.set_state(Gst.State.PAUSED)
            elif pct >= 100 and self._buffering:
                self._buffering = False
                if self._want_playing:
                    self.pb.set_state(Gst.State.PLAYING)
        elif t == Gst.MessageType.EOS:
            self._want_playing = False
            self.pb.set_state(Gst.State.READY)
            self._set_state('stopped')
            self.emit('eos')
        elif t == Gst.MessageType.ERROR:
            err, dbg = msg.parse_error()
            self._want_playing = False
            self.pb.set_state(Gst.State.READY)
            self._set_state('stopped')
            self.emit('error', err.message if err else 'Playback error')
