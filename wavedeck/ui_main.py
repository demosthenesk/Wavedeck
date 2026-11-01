"""Main player panel (normal and window-shade modes)."""
import math
import time

from . import theme as T
from .widgets import Panel, Button, Slider, PANEL_W
from .playlist import fmt_time

MAIN_H = 116
SHADE_H = 14
VIS_X, VIS_Y, VIS_W, VIS_H = 13, 41, 86, 18
N_BARS = 21


class MainPanel(Panel):
    def __init__(self, app):
        super().__init__(app, MAIN_H)
        a = app
        self.marquee_off = 0.0
        self.marquee_w = 0
        self.bars = [0.0] * N_BARS
        self.peaks = [0.0] * N_BARS
        self.peak_hold = [0] * N_BARS
        self._band_map = None
        self._band_rate = None
        self.seek_drag = None

        # title bar
        self.b_menu = self.add(Button(3, 2, 10, 10, 'menu', on_click=lambda m: a.popup_main_menu(None),
                                      flat=True, size=7))
        self.b_min = self.add(Button(239, 2, 10, 10, 'min', on_click=lambda m: a.minimize(), flat=True, size=6))
        self.b_shade = self.add(Button(250, 2, 10, 10, 'shade', on_click=lambda m: a.toggle_shade(), flat=True, size=6))
        self.b_close = self.add(Button(261, 2, 10, 10, 'close', on_click=lambda m: a.quit_app(), flat=True, size=6))

        # LCD click zones
        self.time_zone = self.add(_Zone(22, 20, 62, 18, lambda m: a.toggle_time_mode(),
                                        context=lambda ev: a.popup_menu('time', ev)))
        self.vis_zone = self.add(_Zone(VIS_X, VIS_Y, VIS_W, VIS_H, lambda m: a.cycle_vis(),
                                       context=lambda ev: a.popup_menu('vis', ev)))
        self.title_zone = self.add(_Zone(110, 20, 156, 18, None,
                                         context=lambda ev: a.popup_menu('title', ev)))

        # sliders
        self.vol = self.add(Slider(108, 57, 68, 10, lambda: a.cfg['volume'], self._set_vol,
                                   on_feedback=self._fb_vol, on_end=lambda s: a.clear_feedback(), knob=8))
        self.bal = self.add(Slider(180, 57, 38, 10, lambda: (a.cfg['balance'] + 1) / 2.0, self._set_bal,
                                   center=0.5, fill_from=0.5, on_feedback=self._fb_bal,
                                   on_end=lambda s: a.clear_feedback(), knob=8))
        self.b_eq = self.add(Button(222, 57, 22, 11, label='EQ', size=6.5, on_click=lambda m: a.toggle_eq_panel(),
                                    active=lambda: a.cfg['show_eq'],
                                    context=lambda ev: a.popup_menu('eqbtn', ev)))
        self.b_pl = self.add(Button(246, 57, 22, 11, label='PL', size=6.5, on_click=lambda m: a.toggle_pl_panel(),
                                    active=lambda: a.cfg['show_pl'],
                                    context=lambda ev: a.popup_menu('plbtn', ev)))
        self.seek = self.add(Slider(8, 71, 259, 10, self._get_seek, self._set_seek, knob=26,
                                    on_feedback=self._fb_seek, on_end=self._end_seek,
                                    context=lambda ev: a.popup_menu('seek', ev)))
        self.seek.enabled = lambda: a.engine.state != 'stopped' and a.engine.duration() > 0

        # transport
        x = 8
        self.b_prev = self.add(Button(x, 86, 23, 18, 'prev', on_click=a.prev_clicked, size=8,
                                      context=lambda ev: a.popup_menu('prev', ev)))
        self.b_play = self.add(Button(x + 23, 86, 23, 18, 'play', on_click=a.play_clicked, size=8,
                                      context=lambda ev: a.popup_menu('play', ev)))
        self.b_pause = self.add(Button(x + 46, 86, 23, 18, 'pause', on_click=lambda m: a.pause_toggle(), size=8,
                                       context=lambda ev: a.popup_menu('pause', ev)))
        self.b_stop = self.add(Button(x + 69, 86, 23, 18, 'stop', on_click=a.stop_clicked, size=8,
                                      context=lambda ev: a.popup_menu('stop', ev)))
        self.b_next = self.add(Button(x + 92, 86, 22, 18, 'next', on_click=a.next_clicked, size=8,
                                      context=lambda ev: a.popup_menu('next', ev)))
        self.b_eject = self.add(Button(127, 87, 22, 16, 'eject', on_click=a.eject_clicked, size=8,
                                       context=lambda ev: a.popup_menu('eject', ev)))
        self.b_shuf = self.add(Button(157, 89, 44, 13, label='SHUFFLE', size=6.5, on_click=lambda m: a.toggle_shuffle(),
                                      active=lambda: a.cfg['shuffle'],
                                      context=lambda ev: a.popup_menu('shuffle', ev)))
        self.b_rep = self.add(Button(203, 89, 36, 13, label='REPEAT', size=6, on_click=lambda m: a.toggle_repeat(),
                                     active=lambda: a.cfg['repeat'],
                                     context=lambda ev: a.popup_menu('repeat', ev)))
        self.b_logo = self.add(Button(241, 86, 26, 18, 'logo', on_click=lambda m: a.about(), flat=True, size=9))

        self.normal_ctls = list(self.controls)
        # shade-mode controls
        self.shade_ctls = [
            self.b_menu,
            Button(150, 2, 9, 10, 'prev', on_click=a.prev_clicked, flat=True, size=5),
            Button(159, 2, 9, 10, 'play', on_click=a.play_clicked, flat=True, size=5),
            Button(168, 2, 9, 10, 'pause', on_click=lambda m: a.pause_toggle(), flat=True, size=5),
            Button(177, 2, 9, 10, 'stop', on_click=a.stop_clicked, flat=True, size=5),
            Button(186, 2, 9, 10, 'next', on_click=a.next_clicked, flat=True, size=5),
            Button(195, 2, 9, 10, 'eject', on_click=a.eject_clicked, flat=True, size=5),
            _Zone(206, 1, 30, 12, lambda m: a.toggle_time_mode()),
            self.b_min,
            Button(250, 2, 10, 10, 'unshade', on_click=lambda m: a.toggle_shade(), flat=True, size=6),
            self.b_close,
        ]
        self.set_shade(app.cfg['shade'])

    # ----------------------------------------------------------- shade
    def set_shade(self, on):
        self.shade = on
        self.h = SHADE_H if on else MAIN_H
        self.controls = self.shade_ctls if on else self.normal_ctls
        self.update_size()
        self.queue_draw()

    def on_double(self, x, y, ev):
        if y < 14:
            self.app.toggle_shade()
        elif not self.shade and self.title_zone.hit(x, y):
            self.app.file_info()

    # ----------------------------------------------------------- slider glue
    def _set_vol(self, v, final):
        self.app.set_volume(v)

    def _fb_vol(self, s):
        self.app.set_feedback('VOLUME: %d%%' % round(self.app.cfg['volume'] * 100))

    def _set_bal(self, v, final):
        self.app.set_balance(v * 2 - 1)

    def _fb_bal(self, s):
        b = self.app.cfg['balance']
        if abs(b) < 0.01:
            self.app.set_feedback('BALANCE: CENTER')
        else:
            self.app.set_feedback('BALANCE: %d%% %s' % (round(abs(b) * 100), 'LEFT' if b < 0 else 'RIGHT'))

    def _get_seek(self):
        if self.seek_drag is not None:
            return self.seek_drag
        e = self.app.engine
        d = e.duration()
        if e.state == 'stopped' or not d:
            return 0.0
        return min(1.0, e.position() / d)

    def _set_seek(self, v, final):
        self.seek_drag = v
        if final:
            self.app.engine.seek(v * self.app.engine.duration())
            self.seek_drag = None

    def _fb_seek(self, s):
        d = self.app.engine.duration()
        if d and self.seek_drag is not None:
            self.app.set_feedback('SEEK TO: %s/%s (%d%%)' % (fmt_time(self.seek_drag * d), fmt_time(d),
                                                              round(self.seek_drag * 100)))

    def _end_seek(self, s):
        self.app.clear_feedback()

    # ----------------------------------------------------------- animation
    def tick(self):
        e = self.app.engine
        mode = self.app.cfg['vis_mode']
        if mode == 'spectrum':
            self._update_bars(e)
        self.marquee_off += 1.0
        self.queue_draw()

    def _update_bars(self, e):
        rate = e.rate or 44100
        if self._band_map is None or self._band_rate != rate:
            nyq = rate / 2.0
            n = len(e.spectrum)
            edges = [50 * (16000 / 50.0) ** (i / float(N_BARS)) for i in range(N_BARS + 1)]
            m = []
            for i in range(N_BARS):
                lo = int(edges[i] / nyq * n)
                hi = max(lo + 1, int(edges[i + 1] / nyq * n))
                m.append((min(lo, n - 1), min(hi, n)))
            self._band_map, self._band_rate = m, rate
        playing = e.state == 'playing'
        spec = e.spectrum
        for i, (lo, hi) in enumerate(self._band_map):
            if playing and hi > lo:
                mag = max(spec[lo:hi])
                # gentle tilt so highs are visible
                mag += 6.0 * i / N_BARS
                v = max(0.0, min(1.0, (mag + 68.0) / 62.0))
            else:
                v = 0.0
            tgt = v * VIS_H
            self.bars[i] = tgt if tgt > self.bars[i] else max(tgt, self.bars[i] - 1.2)
            if self.bars[i] >= self.peaks[i]:
                self.peaks[i] = self.bars[i]
                self.peak_hold[i] = 12
            elif self.peak_hold[i] > 0:
                self.peak_hold[i] -= 1
            else:
                self.peaks[i] = max(0.0, self.peaks[i] - 0.5)

    # ----------------------------------------------------------- painting
    def paint(self, cr, th):
        if self.shade:
            self._paint_shade(cr, th)
            return
        self.title_bar(cr, th, 'WAVEDECK')
        T.bevel(cr, 1, 15, PANEL_W - 2, MAIN_H - 16, th['body'], th['body_hi'], th['body_lo'])
        # LCD left
        T.bevel(cr, 8, 18, 96, 44, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        self._paint_status(cr, th, 12, 23)
        self._paint_time(cr, th)
        self._paint_vis(cr, th)
        # LCD right / info
        T.bevel(cr, 108, 18, 160, 22, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        self._paint_marquee(cr, th)
        a = self.app
        kbps, khz, ch = a.stream_info()
        T.bevel(cr, 108, 43, 24, 11, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        T.text(cr, kbps, 130, 44.5, 7, th['lcd_fg'], mono=True, align='right')
        T.text(cr, 'kbps', 134, 44.5, 6.5, th['text'])
        T.bevel(cr, 156, 43, 18, 11, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        T.text(cr, khz, 172, 44.5, 7, th['lcd_fg'], mono=True, align='right')
        T.text(cr, 'kHz', 177, 44.5, 6.5, th['text'])
        T.text(cr, 'mono', 203, 44.5, 6.5, th['lcd_fg'] if ch == 1 else th['body_hi'], bold=ch == 1)
        T.text(cr, 'stereo', 231, 44.5, 6.5, th['lcd_fg'] if ch and ch >= 2 else th['body_hi'], bold=bool(ch and ch >= 2))
        # separators
        T.rect(cr, 6, 84, PANEL_W - 12, 1, th['body_lo'])
        T.rect(cr, 6, 85, PANEL_W - 12, 1, th['body_hi'])

    def _paint_status(self, cr, th, x, y):
        st = self.app.engine.state
        g = {'playing': 'play', 'paused': 'pause'}.get(st, 'stop')
        T.icon(cr, g, x + 3.5, y + 4, 7, th['lcd_fg'] if st != 'stopped' else th['lcd_dim'])
        if st == 'playing':
            T.rect(cr, x, y + 10, 7, 1.5, th['lcd_fg'])

    def _time_value(self):
        e = self.app.engine
        if e.state == 'stopped':
            return None
        pos = e.position()
        if self.app.cfg['time_remaining']:
            d = e.duration()
            if d:
                return -(max(0.0, d - pos))
        return pos

    def _time_digits(self):
        v = self._time_value()
        if v is None:
            return ' ', '  ', '  '
        neg = v < 0
        sec = int(abs(v)) if not neg else int(math.ceil(abs(v) - 1e-6))
        m, s = divmod(sec, 60)
        if m > 99:
            m, s = divmod(m, 60)  # show hh:mm
        return ('-' if neg else ' '), '%02d' % m, '%02d' % s

    def _paint_time(self, cr, th):
        sign, mm, ss = self._time_digits()
        on, dim = th['lcd_fg'], th['lcd_dim']
        if self.app.engine.state == 'paused' and int(time.time() * 2) % 2:
            on = dim
        x0, y0, w, h = 33, 22, 10, 15
        T.seg_digit(cr, sign, 22, y0, 8, h, on, dim, 1.8)
        T.seg_digit(cr, mm[0], x0, y0, w, h, on, dim)
        T.seg_digit(cr, mm[1], x0 + 13, y0, w, h, on, dim)
        T.rect(cr, x0 + 25, y0 + 4, 2, 2, on if mm.strip() else dim)
        T.rect(cr, x0 + 25, y0 + 10, 2, 2, on if mm.strip() else dim)
        T.seg_digit(cr, ss[0], x0 + 30, y0, w, h, on, dim)
        T.seg_digit(cr, ss[1], x0 + 43, y0, w, h, on, dim)

    def _paint_vis(self, cr, th):
        mode = self.app.cfg['vis_mode']
        x, y, w, h = VIS_X, VIS_Y, VIS_W, VIS_H
        # faint grid dots
        for gy in range(y + 1, y + h, 3):
            for gx in range(x + 1, x + w, 4):
                T.rect(cr, gx, gy, 1, 1, th['lcd_dim'])
        if mode == 'spectrum':
            bw = w / float(N_BARS)
            for i, v in enumerate(self.bars):
                bx = x + i * bw
                hgt = int(v)
                for py in range(hgt):
                    f = py / float(h)
                    c = th['vis_lo'] if f < 0.5 else (th['vis_mid'] if f < 0.8 else th['vis_hi'])
                    T.rect(cr, bx, y + h - 1 - py, bw - 1, 1, c)
                pk = int(self.peaks[i])
                if pk > 0:
                    T.rect(cr, bx, y + h - 1 - pk, bw - 1, 1, th['peak'])
        elif mode == 'scope':
            sc = self.app.engine.scope if self.app.engine.state == 'playing' else []
            T.rgba(cr, th['scope'])
            cr.set_line_width(1.0)
            if sc:
                n = len(sc)
                for i in range(n):
                    px = x + i * (w - 1) / float(n - 1)
                    py = y + h / 2.0 - max(-1.0, min(1.0, sc[i] * 1.6)) * (h / 2.0 - 1)
                    if i == 0:
                        cr.move_to(px, py)
                    else:
                        cr.line_to(px, py)
                cr.stroke()
            else:
                T.rect(cr, x, y + h / 2.0, w, 1, th['scope'])

    def _paint_marquee(self, cr, th):
        a = self.app
        fb = a.feedback_text()
        x0, y0, w = 112, 23, 152
        cr.save()
        cr.rectangle(x0, 19, w, 20)
        cr.clip()
        if fb:
            T.text(cr, fb, x0, y0, 8, th['lcd_fg'], mono=True)
        else:
            s = a.marquee_text()
            tw = T.text_width(cr, s, 8, mono=True)
            if tw <= w or not a.cfg['autoscroll']:
                self.marquee_off = 0
                T.text(cr, s, x0, y0, 8, th['lcd_fg'], mono=True)
            else:
                full = s + '   •   '
                fw = T.text_width(cr, full, 8, mono=True)
                off = self.marquee_off % fw
                T.text(cr, full + full, x0 - off, y0, 8, th['lcd_fg'], mono=True)
        cr.restore()

    def _paint_shade(self, cr, th):
        T.rect(cr, 0, 0, PANEL_W, SHADE_H, th['title'])
        T.bevel(cr, 16, 1, 132, 12, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        cr.save()
        cr.rectangle(18, 1, 128, 12)
        cr.clip()
        s = self.app.feedback_text() or self.app.marquee_text()
        tw = T.text_width(cr, s, 7, mono=True)
        if tw > 126 and self.app.cfg['autoscroll']:
            full = s + '   •   '
            fw = T.text_width(cr, full, 7, mono=True)
            off = self.marquee_off % fw
            T.text(cr, full + full, 19 - off, 2.5, 7, th['lcd_fg'], mono=True)
        else:
            T.text(cr, s, 19, 2.5, 7, th['lcd_fg'], mono=True)
        cr.restore()
        sign, mm, ss = self._time_digits()
        txt = ('%s%s:%s' % (sign.strip(), mm, ss)) if mm.strip() else ''
        T.bevel(cr, 206, 1, 30, 12, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        T.text(cr, txt, 233, 2.5, 7, th['lcd_fg'], mono=True, align='right')


class _Zone(Button):
    """Invisible clickable region."""

    def __init__(self, x, y, w, h, on_click, context=None):
        super().__init__(x, y, w, h, on_click=on_click, context=context, flat=True)

    def draw(self, cr, th):
        pass
