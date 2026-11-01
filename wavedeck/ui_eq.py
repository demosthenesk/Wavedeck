"""Graphic equalizer panel: 10 bands + preamp, ON/AUTO, presets, response graph."""
from . import theme as T
from .widgets import Panel, Button, Slider, PANEL_W
from .engine import EQ_LABELS

EQ_H = 116
BAND_X0 = 78
BAND_STEP = 18
SL_Y, SL_H = 40, 60


def db_to_v(db):
    return (db + 12.0) / 24.0


def v_to_db(v):
    return round(v * 24.0 - 12.0, 1)


class EqPanel(Panel):
    def __init__(self, app):
        super().__init__(app, EQ_H)
        a = app
        self.add(Button(261, 2, 10, 10, 'close', on_click=lambda m: a.toggle_eq_panel(), flat=True, size=6))
        self.add(Button(10, 19, 28, 12, label='ON', size=6.5, active=lambda: a.cfg['eq_enabled'],
                        on_click=lambda m: a.toggle_eq_enabled(),
                        context=lambda ev: a.popup_menu('eq_on', ev)))
        self.add(Button(40, 19, 34, 12, label='AUTO', size=6.5, active=lambda: a.cfg['eq_auto'],
                        on_click=lambda m: a.toggle_eq_auto(),
                        context=lambda ev: a.popup_menu('eq_auto', ev)))
        self.add(Button(214, 19, 52, 12, label='PRESETS', size=6.5,
                        on_click=lambda m: a.popup_menu('presets', None)))
        self.pre = self.add(Slider(18, SL_Y, 12, SL_H, lambda: db_to_v(a.cfg['eq_preamp']), self._set_pre,
                                   vertical=True, center=0.5, fill_from=0.5, knob=7,
                                   on_feedback=lambda s: a.set_feedback('PREAMP: %+.1f DB' % a.cfg['eq_preamp']),
                                   on_end=lambda s: a.clear_feedback()))
        self.bands = []
        for i in range(10):
            sl = Slider(BAND_X0 + i * BAND_STEP, SL_Y, 12, SL_H,
                        (lambda i=i: db_to_v(a.cfg['eq_gains'][i])),
                        (lambda v, f, i=i: self._set_band(i, v, f)),
                        vertical=True, center=0.5, fill_from=0.5, knob=7,
                        on_feedback=(lambda s, i=i: a.set_feedback('EQ: %sHZ %+.1f DB' % (
                            EQ_LABELS[i], a.cfg['eq_gains'][i]))),
                        on_end=lambda s: a.clear_feedback())
            self.bands.append(self.add(sl))
        # dB label hot-spots: set all bands to +12 / 0 / -12
        self.add(_Label(40, SL_Y - 1, 30, 9, '+12db', lambda m: a.set_all_bands(12)))
        self.add(_Label(40, SL_Y + SL_H / 2.0 - 4.5, 30, 9, '+0db', lambda m: a.set_all_bands(0)))
        self.add(_Label(40, SL_Y + SL_H - 8, 30, 9, '-12db', lambda m: a.set_all_bands(-12)))

    def _set_pre(self, v, final):
        self.app.set_preamp(v_to_db(v))

    def _set_band(self, i, v, final):
        self.app.set_band(i, v_to_db(v))

    def on_double(self, x, y, ev):
        for i, sl in enumerate(self.bands):
            if sl.hit(x, y):
                self.app.set_band(i, 0.0)
                return
        if self.pre.hit(x, y):
            self.app.set_preamp(0.0)

    def on_scroll(self, d, x, y, ev):
        for i, sl in enumerate(self.bands):
            if sl.x - 3 <= x < sl.x + sl.w + 3 and SL_Y <= y < SL_Y + SL_H:
                self.app.set_band(i, max(-12, min(12, self.app.cfg['eq_gains'][i] + d)))
                return
        if self.pre.x - 3 <= x < self.pre.x + self.pre.w + 3:
            self.app.set_preamp(max(-12, min(12, self.app.cfg['eq_preamp'] + d)))
            return
        super().on_scroll(d, x, y, ev)

    def paint(self, cr, th):
        self.title_bar(cr, th, 'EQUALIZER')
        T.bevel(cr, 1, 15, PANEL_W - 2, EQ_H - 16, th['body'], th['body_hi'], th['body_lo'])
        # graph
        gx, gy, gw, gh = 82, 18, 128, 19
        T.bevel(cr, gx, gy, gw, gh, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        T.rect(cr, gx + 2, gy + gh / 2.0, gw - 4, 1, th['lcd_dim'])
        cfg = self.app.cfg
        pre_y = gy + gh / 2.0 - cfg['eq_preamp'] / 12.0 * (gh / 2.0 - 2)
        for xx in range(int(gx + 2), int(gx + gw - 2), 3):
            T.rect(cr, xx, pre_y, 1.5, 1, th['text'])
        pts = [(gx + 4 + i * (gw - 8) / 9.0, gy + gh / 2.0 - g / 12.0 * (gh / 2.0 - 2))
               for i, g in enumerate(cfg['eq_gains'])]
        T.rgba(cr, th['lcd_fg'] if cfg['eq_enabled'] else th['lcd_dim'])
        cr.set_line_width(1.2)
        cr.move_to(*pts[0])
        for i in range(len(pts) - 1):   # Catmull-Rom -> Bezier
            p0 = pts[i - 1] if i > 0 else pts[i]
            p1, p2 = pts[i], pts[i + 1]
            p3 = pts[i + 2] if i + 2 < len(pts) else p2
            c1 = (p1[0] + (p2[0] - p0[0]) / 6.0, p1[1] + (p2[1] - p0[1]) / 6.0)
            c2 = (p2[0] - (p3[0] - p1[0]) / 6.0, p2[1] - (p3[1] - p1[1]) / 6.0)
            cr.curve_to(c1[0], c1[1], c2[0], c2[1], p2[0], p2[1])
        cr.stroke()
        # labels under sliders
        ly = SL_Y + SL_H + 3
        T.text(cr, 'PRE', 24, ly, 6.5, th['text'], bold=True, align='center')
        for i, lab in enumerate(EQ_LABELS):
            T.text(cr, lab, BAND_X0 + i * BAND_STEP + 6, ly, 6.5, th['text'], bold=True, align='center')
        # tick marks
        for i in range(10):
            x = BAND_X0 + i * BAND_STEP + 6
            for k in range(5):
                T.rect(cr, x + 7, SL_Y + 3 + k * (SL_H - 7) / 4.0, 2, 1, th['body_hi'])


class _Label(Button):
    def __init__(self, x, y, w, h, label, on_click):
        super().__init__(x, y, w, h, on_click=on_click, flat=True)
        self.lab = label

    def draw(self, cr, th):
        T.text(cr, self.lab, self.x + self.w - 2, self.y + 1, 6, th['btn_on'] if self.down else th['text'],
               bold=True, align='right')
