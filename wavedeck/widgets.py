"""Tiny retained-mode control toolkit drawn with Cairo on a Gtk.DrawingArea."""
import gi
gi.require_version('Gtk', '3.0')
gi.require_version('Gdk', '3.0')
from gi.repository import Gtk, Gdk

from . import theme as T

PANEL_W = 275


def mods(state):
    return {
        'shift': bool(state & Gdk.ModifierType.SHIFT_MASK),
        'ctrl': bool(state & Gdk.ModifierType.CONTROL_MASK),
        'alt': bool(state & Gdk.ModifierType.MOD1_MASK),
    }


class Ctl:
    def __init__(self, x, y, w, h, on_click=None, context=None, tip=None):
        self.x, self.y, self.w, self.h = x, y, w, h
        self.on_click = on_click
        self.context = context
        self.tip = tip
        self.visible = True
        self.down = False
        self.hover = False

    def hit(self, x, y):
        return self.visible and self.x <= x < self.x + self.w and self.y <= y < self.y + self.h

    def press(self, x, y, ev):
        self.down = True

    def drag(self, x, y, ev):
        self.down = self.hit(x, y)

    def release(self, x, y, ev):
        inside = self.hit(x, y)
        self.down = False
        if inside and self.on_click:
            self.on_click(mods(ev.state))

    def draw(self, cr, th):
        pass


class Button(Ctl):
    def __init__(self, x, y, w, h, glyph=None, label=None, on_click=None, context=None,
                 active=None, flat=False, size=None, tip=None):
        super().__init__(x, y, w, h, on_click, context, tip)
        self.glyph = glyph
        self.label = label
        self.active = active
        self.flat = flat
        self.size = size

    def draw(self, cr, th):
        on = bool(self.active and self.active())
        if self.flat:
            if self.down:
                T.rect(cr, self.x, self.y, self.w, self.h, th['btn_lo'])
        else:
            T.bevel(cr, self.x, self.y, self.w, self.h, th['btn_lo'] if self.down else th['btn'],
                    th['btn_hi'], th['btn_lo'], inset=self.down)
        col = th['btn_on'] if on else th['btn_icon']
        ox = oy = 0.5 if self.down else 0
        if self.glyph:
            s = self.size or min(self.w, self.h) * 0.5
            T.icon(cr, self.glyph, self.x + self.w / 2.0 + ox, self.y + self.h / 2.0 + oy, s, col)
        if self.label:
            cx = self.x + self.w / 2.0 + (2.5 if self.active is not None else 0)
            T.text(cr, self.label, cx + ox, self.y + (self.h - (self.size or 7)) / 2.0 - 1 + oy,
                   self.size or 7, col, bold=True, align='center')
        if self.active is not None:
            # little LED
            T.rect(cr, self.x + 3, self.y + self.h / 2.0 - 1, 2, 2, th['btn_on'] if on else th['btn_lo'])


class Slider(Ctl):
    """value in [0,1]. vertical sliders have 1 at the top."""

    def __init__(self, x, y, w, h, get, set_, vertical=False, center=None, fill_from=0.0,
                 on_feedback=None, on_end=None, knob=6, context=None, tip=None):
        super().__init__(x, y, w, h, context=context, tip=tip)
        self.get, self.set = get, set_
        self.vertical = vertical
        self.center = center
        self.fill_from = fill_from
        self.on_feedback = on_feedback
        self.on_end = on_end
        self.knob = knob
        self.enabled = lambda: True

    def _val(self, x, y):
        if self.vertical:
            span = self.h - self.knob
            v = 1.0 - (y - self.y - self.knob / 2.0) / float(span)
        else:
            span = self.w - self.knob
            v = (x - self.x - self.knob / 2.0) / float(span)
        v = max(0.0, min(1.0, v))
        if self.center is not None and abs(v - self.center) < 0.04:
            v = self.center
        return v

    def press(self, x, y, ev):
        if not self.enabled():
            return
        self.down = True
        self.set(self._val(x, y), False)
        if self.on_feedback:
            self.on_feedback(self)

    def drag(self, x, y, ev):
        if self.down:
            self.set(self._val(x, y), False)
            if self.on_feedback:
                self.on_feedback(self)

    def release(self, x, y, ev):
        if self.down:
            self.down = False
            self.set(self._val(x, y), True)
            if self.on_end:
                self.on_end(self)

    def draw(self, cr, th):
        v = self.get()
        if v is None:
            v = 0.0
        en = self.enabled()
        if self.vertical:
            tx = self.x + self.w / 2.0 - 2
            T.bevel(cr, tx, self.y, 4, self.h, th['track'], th['body_hi'], th['body_lo'], inset=True)
            ky = self.y + (1.0 - v) * (self.h - self.knob)
            fy = self.y + (1.0 - self.fill_from) * (self.h - self.knob) + self.knob / 2.0
            top, bot = sorted((ky + self.knob / 2.0, fy))
            if en:
                T.rect(cr, tx + 1, top, 2, bot - top, th['fill'])
            T.bevel(cr, self.x, ky, self.w, self.knob, th['knob'] if not self.down else th['btn_on'],
                    th['btn_hi'], th['btn_lo'])
        else:
            ty = self.y + self.h / 2.0 - 2
            T.bevel(cr, self.x, ty, self.w, 4, th['track'], th['body_hi'], th['body_lo'], inset=True)
            kx = self.x + v * (self.w - self.knob)
            fx = self.x + self.fill_from * (self.w - self.knob) + self.knob / 2.0
            a, b = sorted((kx + self.knob / 2.0, fx))
            if en:
                T.rect(cr, a, ty + 1, b - a, 2, th['fill'])
            T.bevel(cr, kx, self.y + 1, self.knob, self.h - 2, th['knob'] if not self.down else th['btn_on'],
                    th['btn_hi'], th['btn_lo'])


class Panel(Gtk.DrawingArea):
    """Base drawing panel. Coordinates are logical (275 px wide) and scaled."""

    def __init__(self, app, height):
        super().__init__()
        self.app = app
        self.h = height
        self.controls = []
        self.capture = None
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK |
                        Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.SCROLL_MASK |
                        Gdk.EventMask.SMOOTH_SCROLL_MASK | Gdk.EventMask.LEAVE_NOTIFY_MASK)
        self.connect('draw', self._on_draw)
        self.connect('button-press-event', self._on_press)
        self.connect('button-release-event', self._on_release)
        self.connect('motion-notify-event', self._on_motion)
        self.connect('scroll-event', self._on_scroll)
        self.update_size()

    @property
    def s(self):
        return self.app.scale

    def update_size(self):
        self.set_size_request(int(PANEL_W * self.s), int(self.h * self.s))

    def add(self, c):
        self.controls.append(c)
        return c

    def _xy(self, ev):
        return ev.x / self.s, ev.y / self.s

    def _on_draw(self, w, cr):
        cr.scale(self.s, self.s)
        th = self.app.theme
        T.rect(cr, 0, 0, PANEL_W, self.h, th['body'])
        self.paint(cr, th)
        for c in self.controls:
            if c.visible:
                c.draw(cr, th)
        self.paint_over(cr, th)
        return True

    def paint(self, cr, th):
        pass

    def paint_over(self, cr, th):
        pass

    def title_bar(self, cr, th, label, h=14):
        T.rect(cr, 0, 0, PANEL_W, h, th['title'])
        T.rect(cr, 0, h - 1, PANEL_W, 1, th['body_lo'])
        # grip lines
        for i in range(3):
            T.rect(cr, 18, 4 + i * 2.5, 70, 1, th['body_hi'])
            T.rect(cr, PANEL_W - 125, 4 + i * 2.5, 75, 1, th['body_hi'])
        w = T.text_width(cr, label, 7, bold=True)
        T.rect(cr, PANEL_W / 2.0 - w / 2 - 5, 1, w + 10, h - 3, th['title'])
        T.text(cr, label, PANEL_W / 2.0, 3, 7, th['title_fg'], bold=True, align='center')

    def _on_press(self, w, ev):
        self.app.focus_panel = self
        x, y = self._xy(ev)
        if ev.type == Gdk.EventType._2BUTTON_PRESS:
            self.on_double(x, y, ev)
            return True
        if ev.type != Gdk.EventType.BUTTON_PRESS:
            return True
        for c in reversed(self.controls):
            if c.hit(x, y):
                if ev.button == 3 and c.context:
                    c.context(ev)
                    return True
                if ev.button == 1 and not (isinstance(c, Button) and c.on_click is None):
                    self.capture = c
                    c.press(x, y, ev)
                    self.queue_draw()
                    return True
                if ev.button == 2 and isinstance(c, Slider) and c.center is not None:
                    c.set(c.center, True)
                    self.queue_draw()
                    return True
        return self.on_background_press(x, y, ev)

    def on_background_press(self, x, y, ev):
        if ev.button == 1:
            self.app.begin_move(ev)
            return True
        if ev.button == 3:
            self.app.popup_main_menu(ev)
            return True
        return False

    def on_double(self, x, y, ev):
        pass

    def _on_release(self, w, ev):
        if self.capture:
            c, self.capture = self.capture, None
            x, y = self._xy(ev)
            c.release(x, y, ev)
            self.queue_draw()
            return True
        return self.on_background_release(*self._xy(ev), ev)

    def on_background_release(self, x, y, ev):
        return False

    def _on_motion(self, w, ev):
        x, y = self._xy(ev)
        if self.capture:
            self.capture.drag(x, y, ev)
            self.queue_draw()
            return True
        return self.on_background_motion(x, y, ev)

    def on_background_motion(self, x, y, ev):
        return False

    def _on_scroll(self, w, ev):
        d = 0
        if ev.direction == Gdk.ScrollDirection.UP:
            d = 1
        elif ev.direction == Gdk.ScrollDirection.DOWN:
            d = -1
        elif ev.direction == Gdk.ScrollDirection.SMOOTH:
            ok, dx, dy = ev.get_scroll_deltas()
            d = -dy
        if d:
            self.on_scroll(d, *self._xy(ev), ev)
        return True

    def on_scroll(self, d, x, y, ev):
        self.app.change_volume(0.04 * d)
