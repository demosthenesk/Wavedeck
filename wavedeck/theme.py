"""Colour themes and low-level Cairo drawing helpers.

All artwork is drawn procedurally - no bitmaps are taken from any other player.
"""
import math
import cairo


def hexc(s, a=1.0):
    s = s.lstrip('#')
    return (int(s[0:2], 16) / 255.0, int(s[2:4], 16) / 255.0, int(s[4:6], 16) / 255.0, a)


THEMES = {
    'Graphite Amber': dict(
        body='#2a2d33', body_hi='#40444c', body_lo='#15171a', title='#1d1f23', title_fg='#d8d2c4',
        title_act='#ffb347', lcd='#0c0d0b', lcd_fg='#ffb000', lcd_dim='#2a2108', text='#c9c3b6',
        btn='#3a3e46', btn_hi='#5a5f69', btn_lo='#1b1d21', btn_icon='#e6e1d6', btn_on='#ffb000',
        track='#121316', fill='#c27f00', knob='#d9d3c6', pl_bg='#0c0d0b', pl_fg='#d8c08a',
        pl_cur='#ffffff', pl_sel='#3b2e10', vis_lo='#3fae4a', vis_mid='#e8c33a', vis_hi='#e04a2a',
        peak='#f2efe6', scope='#ffb000'),
    'Midnight Teal': dict(
        body='#1d2633', body_hi='#334257', body_lo='#0c1118', title='#141b25', title_fg='#cfe3f2',
        title_act='#5ef2d0', lcd='#060b10', lcd_fg='#5ef2d0', lcd_dim='#0f2a27', text='#a9c4d6',
        btn='#2a3747', btn_hi='#46596f', btn_lo='#0e141c', btn_icon='#dbeaf5', btn_on='#5ef2d0',
        track='#0a0f15', fill='#2aa58c', knob='#cfe3f2', pl_bg='#060b10', pl_fg='#7fd6c4',
        pl_cur='#ffffff', pl_sel='#123a3a', vis_lo='#1f8fd6', vis_mid='#5ef2d0', vis_hi='#f25e9b',
        peak='#ffffff', scope='#5ef2d0'),
    'Phosphor Green': dict(
        body='#2b2f2b', body_hi='#454b45', body_lo='#141714', title='#1e211e', title_fg='#d5dcd2',
        title_act='#7dff6a', lcd='#020402', lcd_fg='#39ff14', lcd_dim='#0d250b', text='#b9c4b4',
        btn='#3b403b', btn_hi='#5c635c', btn_lo='#181b18', btn_icon='#e3eadf', btn_on='#39ff14',
        track='#0d0f0d', fill='#25a514', knob='#d5dcd2', pl_bg='#020402', pl_fg='#39d414',
        pl_cur='#ffffff', pl_sel='#173a12', vis_lo='#1fa514', vis_mid='#c8f214', vis_hi='#ff5a14',
        peak='#e6ffe0', scope='#39ff14'),
    'Paper Light': dict(
        body='#d9d4c8', body_hi='#f4f0e6', body_lo='#9c968a', title='#c7c1b3', title_fg='#2b2822',
        title_act='#b0400c', lcd='#eae6d6', lcd_fg='#2b2822', lcd_dim='#d4cfbd', text='#3a362e',
        btn='#cfc9bb', btn_hi='#f7f3ea', btn_lo='#8f897c', btn_icon='#2b2822', btn_on='#b0400c',
        track='#b9b3a5', fill='#b0400c', knob='#3a362e', pl_bg='#f2efe4', pl_fg='#2b2822',
        pl_cur='#b0400c', pl_sel='#d8cfb4', vis_lo='#3a7d44', vis_mid='#c99a1a', vis_hi='#b0400c',
        peak='#2b2822', scope='#2b2822'),
}
DEFAULT_THEME = 'Graphite Amber'

FONT = 'DejaVu Sans'
MONO = 'DejaVu Sans Mono'


class Theme:
    def __init__(self, name):
        self.set(name)

    def set(self, name):
        if name not in THEMES:
            name = DEFAULT_THEME
        self.name = name
        self.c = {k: hexc(v) for k, v in THEMES[name].items()}

    def __getitem__(self, k):
        return self.c[k]


def rgba(cr, c, alpha=None):
    if alpha is None:
        cr.set_source_rgba(*c)
    else:
        cr.set_source_rgba(c[0], c[1], c[2], alpha)


def rect(cr, x, y, w, h, c):
    rgba(cr, c)
    aa = cr.get_antialias()
    cr.set_antialias(cairo.ANTIALIAS_NONE)
    cr.rectangle(x, y, w, h)
    cr.fill()
    cr.set_antialias(aa)


def bevel(cr, x, y, w, h, face, hi, lo, inset=False):
    rect(cr, x, y, w, h, face)
    a, b = (lo, hi) if inset else (hi, lo)
    rect(cr, x, y, w, 1, a)
    rect(cr, x, y, 1, h, a)
    rect(cr, x, y + h - 1, w, 1, b)
    rect(cr, x + w - 1, y, 1, h, b)


def text(cr, s, x, y, size, c, bold=False, mono=False, align='left', maxw=None):
    """Draw text with its top at y. Returns the advance width."""
    cr.select_font_face(MONO if mono else FONT, cairo.FONT_SLANT_NORMAL,
                        cairo.FONT_WEIGHT_BOLD if bold else cairo.FONT_WEIGHT_NORMAL)
    cr.set_font_size(size)
    ext = cr.text_extents(s)
    fe = cr.font_extents()
    w = ext.x_advance
    if align == 'center':
        x = x - w / 2.0
    elif align == 'right':
        x = x - w
    rgba(cr, c)
    cr.move_to(x, y + fe[0] * 0.92)
    cr.show_text(s)
    return w


def text_width(cr, s, size, bold=False, mono=False):
    cr.select_font_face(MONO if mono else FONT, cairo.FONT_SLANT_NORMAL,
                        cairo.FONT_WEIGHT_BOLD if bold else cairo.FONT_WEIGHT_NORMAL)
    cr.set_font_size(size)
    return cr.text_extents(s).x_advance


# --- seven segment digits (drawn, LCD style with ghost segments) -------------
SEGS = {
    '0': 'abcdef', '1': 'bc', '2': 'abdeg', '3': 'abcdg', '4': 'bcfg', '5': 'acdfg',
    '6': 'acdefg', '7': 'abc', '8': 'abcdefg', '9': 'abcdfg', '-': 'g', ' ': '',
}


def seg_digit(cr, ch, x, y, w, h, on, dim, t=2.0):
    lit = SEGS.get(ch, '')
    hh = h / 2.0
    geo = {
        'a': (x + t, y, w - 2 * t, t, 'h'),
        'g': (x + t, y + hh - t / 2, w - 2 * t, t, 'h'),
        'd': (x + t, y + h - t, w - 2 * t, t, 'h'),
        'f': (x, y + t * 0.5, t, hh - t, 'v'),
        'b': (x + w - t, y + t * 0.5, t, hh - t, 'v'),
        'e': (x, y + hh + t * 0.5, t, hh - t, 'v'),
        'c': (x + w - t, y + hh + t * 0.5, t, hh - t, 'v'),
    }
    for s, (sx, sy, sw, sh, _o) in geo.items():
        rgba(cr, on if s in lit else dim)
        cr.rectangle(sx, sy, sw, sh)
        cr.fill()


# --- icons --------------------------------------------------------------------
def icon(cr, name, cx, cy, s, c):
    """Small vector glyphs centred on (cx, cy); s = nominal size."""
    rgba(cr, c)
    h = s / 2.0
    if name == 'play':
        cr.move_to(cx - h * 0.7, cy - h)
        cr.line_to(cx + h * 0.9, cy)
        cr.line_to(cx - h * 0.7, cy + h)
        cr.close_path()
        cr.fill()
    elif name == 'pause':
        cr.rectangle(cx - h * 0.8, cy - h, h * 0.55, s)
        cr.rectangle(cx + h * 0.25, cy - h, h * 0.55, s)
        cr.fill()
    elif name == 'stop':
        cr.rectangle(cx - h * 0.8, cy - h * 0.8, h * 1.6, h * 1.6)
        cr.fill()
    elif name in ('prev', 'next'):
        d = -1 if name == 'prev' else 1
        bx = cx + d * h * 0.85
        cr.rectangle(bx - (0 if d > 0 else 0) - 0.75, cy - h, 1.5, s)
        cr.fill()
        for off in (0, h * 0.85):
            tip = cx + d * (h * 0.7) - d * off
            base = tip - d * h * 0.85
            cr.move_to(base, cy - h)
            cr.line_to(tip, cy)
            cr.line_to(base, cy + h)
            cr.close_path()
            cr.fill()
    elif name == 'eject':
        cr.move_to(cx - h, cy + h * 0.25)
        cr.line_to(cx, cy - h)
        cr.line_to(cx + h, cy + h * 0.25)
        cr.close_path()
        cr.fill()
        cr.rectangle(cx - h, cy + h * 0.55, s, h * 0.45)
        cr.fill()
    elif name == 'close':
        cr.set_line_width(1.4)
        cr.move_to(cx - h, cy - h); cr.line_to(cx + h, cy + h)
        cr.move_to(cx + h, cy - h); cr.line_to(cx - h, cy + h)
        cr.stroke()
    elif name == 'min':
        cr.rectangle(cx - h, cy + h - 1.5, s, 1.5)
        cr.fill()
    elif name == 'shade':
        cr.rectangle(cx - h, cy - h, s, 1.5)
        cr.rectangle(cx - h, cy - h + 3, s, 1.5)
        cr.fill()
    elif name == 'unshade':
        cr.set_line_width(1.2)
        cr.rectangle(cx - h + 0.5, cy - h + 0.5, s - 1, s - 1)
        cr.stroke()
    elif name == 'menu':
        for i in range(3):
            cr.rectangle(cx - h, cy - h + 0.5 + i * (s / 3.0), s, 1.3)
        cr.fill()
    elif name == 'shuffle':
        cr.set_line_width(1.2)
        cr.move_to(cx - h, cy - h * 0.6); cr.curve_to(cx, cy - h * 0.6, cx, cy + h * 0.6, cx + h, cy + h * 0.6)
        cr.move_to(cx - h, cy + h * 0.6); cr.curve_to(cx, cy + h * 0.6, cx, cy - h * 0.6, cx + h, cy - h * 0.6)
        cr.stroke()
    elif name == 'repeat':
        cr.set_line_width(1.2)
        cr.arc(cx, cy, h * 0.8, math.radians(30), math.radians(330))
        cr.stroke()
        cr.move_to(cx + h * 0.95, cy - h * 0.75)
        cr.line_to(cx + h * 0.95, cy + h * 0.05)
        cr.line_to(cx + h * 0.2, cy - h * 0.3)
        cr.close_path()
        cr.fill()
    elif name == 'logo':
        # an original "wave deck" glyph: three stacked sine strokes
        cr.set_line_width(1.3)
        for k, amp in enumerate((0.45, 0.75, 0.45)):
            yy = cy - h * 0.55 + k * h * 0.55
            cr.move_to(cx - h * 1.2, yy)
            for i in range(1, 25):
                xx = cx - h * 1.2 + i * (h * 2.4 / 24)
                cr.line_to(xx, yy - math.sin(i / 24.0 * math.pi * 2) * h * 0.3 * amp)
            cr.stroke()
