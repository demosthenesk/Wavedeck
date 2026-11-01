"""Playlist editor panel."""
from gi.repository import Gdk

from . import theme as T
from .widgets import Panel, Button, PANEL_W
from .playlist import fmt_time

LX, LY, LW = 7, 17, 252
SBX, SBW = 261, 8
ROW = 11
FONT = 7.5
BOTTOM = 38
MIN_H = 116


class PlaylistPanel(Panel):
    def __init__(self, app):
        super().__init__(app, max(MIN_H, int(app.cfg['pl_height'])))
        a = app
        self.top = 0
        self.anchor = None
        self.drag_row = None
        self.sb_drag = None
        self.resize = None
        self.add(Button(261, 2, 10, 10, 'close', on_click=lambda m: a.toggle_pl_panel(), flat=True, size=6))
        self.bottom = []
        for i, (lab, menu) in enumerate((('ADD', 'pl_add'), ('REM', 'pl_rem'), ('SEL', 'pl_sel'),
                                         ('MISC', 'pl_misc'))):
            self.bottom.append(self.add(Button(7 + i * 29, 0, 27, 14, label=lab, size=6.5,
                                               on_click=(lambda m, menu=menu: a.popup_menu(menu, None)))))
        self.b_list = self.add(Button(234, 0, 28, 14, label='LIST', size=6.5,
                                      on_click=lambda m: a.popup_menu('pl_list', None)))
        self.mini = []
        for i, g in enumerate(('prev', 'play', 'pause', 'stop', 'next', 'eject')):
            cb = {'prev': a.prev_clicked, 'play': a.play_clicked, 'pause': lambda m: a.pause_toggle(),
                  'stop': a.stop_clicked, 'next': a.next_clicked, 'eject': a.eject_clicked}[g]
            self.mini.append(self.add(Button(127 + i * 9, 0, 9, 9, g, on_click=cb, flat=True, size=5)))
        self.layout()

    # ------------------------------------------------------------ geometry
    def layout(self):
        by = self.h - BOTTOM + 8
        for b in self.bottom:
            b.y = by
        self.b_list.y = by
        for b in self.mini:
            b.y = self.h - 14
        self.update_size()

    @property
    def list_h(self):
        return self.h - LY - BOTTOM

    @property
    def rows_visible(self):
        return max(1, int(self.list_h // ROW))

    def clamp_top(self):
        n = len(self.app.pl.items)
        self.top = max(0, min(self.top, n - self.rows_visible))

    def ensure_visible(self, idx):
        if idx < self.top:
            self.top = idx
        elif idx >= self.top + self.rows_visible:
            self.top = idx - self.rows_visible + 1
        self.clamp_top()

    def row_at(self, x, y):
        if not (LX <= x < LX + LW and LY <= y < LY + self.list_h):
            return None
        r = int((y - LY) // ROW) + self.top
        return r if r < len(self.app.pl.items) else -1

    def _thumb(self):
        n = len(self.app.pl.items)
        vis = self.rows_visible
        th = self.list_h - 2
        if n <= vis:
            return LY + 1, th
        h = max(12, th * vis / float(n))
        y = LY + 1 + (th - h) * self.top / float(n - vis)
        return y, h

    # ------------------------------------------------------------ painting
    def paint(self, cr, th):
        a = self.app
        pl = a.pl
        self.title_bar(cr, th, 'PLAYLIST')
        T.bevel(cr, 1, 15, PANEL_W - 2, self.h - 16, th['body'], th['body_hi'], th['body_lo'])
        T.bevel(cr, LX - 1, LY - 1, LW + 2, self.list_h + 2, th['pl_bg'], th['body_lo'], th['body_hi'])
        self.clamp_top()
        cr.save()
        cr.rectangle(LX, LY, LW, self.list_h)
        cr.clip()
        items = pl.items
        numw = 0
        if a.cfg['pl_numbers'] and items:
            numw = T.text_width(cr, '%d.' % len(items), FONT, mono=True) + 3
        for r in range(self.rows_visible + 1):
            i = self.top + r
            if i >= len(items):
                break
            e = items[i]
            y = LY + r * ROW
            if e.selected:
                T.rect(cr, LX, y, LW, ROW, th['pl_sel'])
            col = th['pl_cur'] if e is pl.current else th['pl_fg']
            if e.missing:
                col = (col[0], col[1], col[2], 0.45)
            bold = e is pl.current
            dur = fmt_time(e.length) if e.length and e.length > 0 else ''
            dw = T.text_width(cr, dur, FONT, mono=True) if dur else 0
            if numw:
                T.text(cr, '%d.' % (i + 1), LX + numw - 2, y + 1, FONT, col, mono=True, align='right')
            cr.save()
            cr.rectangle(LX + numw, y, LW - numw - dw - 6, ROW)
            cr.clip()
            T.text(cr, e.display, LX + numw + 2, y + 1, FONT, col, bold=bold)
            cr.restore()
            if dur:
                T.text(cr, dur, LX + LW - 2, y + 1, FONT, col, mono=True, align='right')
        if self.drag_row is not None and self.drag_row != 'moving':
            pass
        cr.restore()
        # scrollbar
        T.bevel(cr, SBX, LY - 1, SBW, self.list_h + 2, th['track'], th['body_lo'], th['body_hi'])
        ty, thh = self._thumb()
        T.bevel(cr, SBX + 1, ty, SBW - 2, thh, th['btn_on'] if self.sb_drag else th['btn'], th['btn_hi'], th['btn_lo'])
        # bottom info
        by = self.h - BOTTOM + 4
        T.rect(cr, 4, by - 1, PANEL_W - 8, 1, th['body_lo'])
        sel = pl.selected()
        tot, unk = pl.total_length()
        stot, sunk = pl.total_length(sel)
        info = '%s%s/%s%s' % (fmt_time(stot) if sel else '0:00', '+' if sel and sunk else '',
                             fmt_time(tot), '+' if unk and pl.items else '')
        T.bevel(cr, 126, by + 3, 106, 11, th['lcd'], th['body_hi'], th['body_lo'], inset=True)
        T.text(cr, info, 179, by + 4.5, 6.5, th['lcd_fg'], mono=True, align='center')
        e = a.engine
        tt = ''
        if e.state != 'stopped':
            tt = fmt_time(e.position())
        T.text(cr, tt, 230, self.h - 14, 6.5, th['lcd_fg'], mono=True, align='right')
        # resize grip
        for k in range(3):
            for j in range(k + 1):
                T.rect(cr, PANEL_W - 4 - j * 3, self.h - 10 + k * 3, 1.5, 1.5, th['body_hi'])

    # ------------------------------------------------------------ mouse
    def _in_grip(self, x, y):
        return x >= PANEL_W - 12 and y >= self.h - 12

    def on_background_press(self, x, y, ev):
        a = self.app
        pl = a.pl
        if ev.button == 1 and self._in_grip(x, y):
            self.resize = (ev.y_root, self.h)
            return True
        if SBX <= x < SBX + SBW and LY <= y < LY + self.list_h:
            ty, thh = self._thumb()
            if ty <= y < ty + thh:
                self.sb_drag = (y, self.top)
            else:
                self.top += self.rows_visible * (1 if y > ty else -1)
                self.clamp_top()
            self.queue_draw()
            return True
        r = self.row_at(x, y)
        if r is None:
            return super().on_background_press(x, y, ev)
        m = ev.state
        shift = bool(m & Gdk.ModifierType.SHIFT_MASK)
        ctrl = bool(m & Gdk.ModifierType.CONTROL_MASK)
        if r == -1:
            if ev.button == 1 and not ctrl and not shift:
                pl.select_all(False)
            elif ev.button == 3:
                a.popup_menu('pl_ctx', ev)
            return True
        e = pl.items[r]
        if ev.button == 3:
            if not e.selected:
                for it in pl.items:
                    it.selected = False
                e.selected = True
                self.anchor = r
            self.queue_draw()
            a.popup_menu('pl_ctx', ev)
            return True
        if ev.button != 1:
            return True
        if shift and self.anchor is not None:
            lo, hi = sorted((self.anchor, r))
            if not ctrl:
                for it in pl.items:
                    it.selected = False
            for i in range(lo, hi + 1):
                pl.items[i].selected = True
        elif ctrl:
            e.selected = not e.selected
            self.anchor = r
        else:
            if not e.selected:
                for it in pl.items:
                    it.selected = False
                e.selected = True
            self.anchor = r
            self.drag_row = r
        self.queue_draw()
        return True

    def on_double(self, x, y, ev):
        if y < 14:
            return
        r = self.row_at(x, y)
        if r is not None and r >= 0:
            self.drag_row = None
            self.app.play_entry(self.app.pl.items[r])

    def on_background_motion(self, x, y, ev):
        if self.resize:
            y0, h0 = self.resize
            nh = int(h0 + (ev.y_root - y0) / self.s)
            nh = max(MIN_H, MIN_H + round((nh - MIN_H) / float(ROW)) * ROW)
            if nh != self.h:
                self.h = nh
                self.app.cfg['pl_height'] = nh
                self.layout()
                self.app.relayout()
            return True
        if self.sb_drag:
            y0, t0 = self.sb_drag
            n = len(self.app.pl.items)
            vis = self.rows_visible
            ty, thh = self._thumb()
            span = max(1.0, self.list_h - 2 - thh)
            self.top = int(round(t0 + (y - y0) / span * max(0, n - vis)))
            self.clamp_top()
            self.queue_draw()
            return True
        if self.drag_row is not None and ev.state & Gdk.ModifierType.BUTTON1_MASK:
            r = int((y - LY) // ROW) + self.top
            r = max(0, min(len(self.app.pl.items) - 1, r))
            if r != self.drag_row:
                moved = self.app.pl.move_selected(r - self.drag_row)
                self.drag_row += moved
                if self.anchor is not None:
                    self.anchor += moved
                if y < LY:
                    self.top -= 1
                elif y > LY + self.list_h:
                    self.top += 1
                self.clamp_top()
                self.queue_draw()
            return True
        return False

    def on_background_release(self, x, y, ev):
        self.drag_row = None
        if self.resize:
            self.resize = None
            return True
        if self.sb_drag:
            self.sb_drag = None
            self.queue_draw()
            return True
        return False

    def on_scroll(self, d, x, y, ev):
        self.top -= int(round(d * 3)) if abs(d) >= 1 else (-1 if d > 0 else 1)
        self.clamp_top()
        self.queue_draw()

    # ------------------------------------------------------------ keyboard
    def key_nav(self, key, shift=False):
        pl = self.app.pl
        n = len(pl.items)
        if not n:
            return
        cur = self.anchor if self.anchor is not None and self.anchor < n else -1
        step = {'up': -1, 'down': 1, 'pgup': -self.rows_visible, 'pgdn': self.rows_visible,
                'home': -n, 'end': n}[key]
        new = max(0, min(n - 1, (cur if cur >= 0 else 0) + step))
        if shift and cur >= 0:
            lo, hi = sorted((cur, new))
            for i in range(lo, hi + 1):
                pl.items[i].selected = True
        else:
            for it in pl.items:
                it.selected = False
            pl.items[new].selected = True
        self.anchor = new
        self.ensure_visible(new)
        self.queue_draw()
