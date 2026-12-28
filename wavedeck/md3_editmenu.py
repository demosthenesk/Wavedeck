"""The m menu of the MilkDrop 3 visualizer (phase 5): preset editing drawn over the picture,
with the items and keys of the MilkDrop 3 manual:

  MOTION, drawing: custom shapes / custom waves / simple waveform / borders, motion vectors,
  post-processing, misc., edit ... code, do a preset mash-up

  Up/Down choose an item or change its value, Right/Enter open the item or keep the value,
  Left back, PgUp/PgDn change faster, Shift+Up/Down change slowly, Esc cancel or close.

Values change live on the running preset (EditSession.set_value); the code items open the
preset editor at that section.
"""
import glob
import os

from gi.repository import Gdk

from . import md3_editor as ED
from . import md3_presetdoc as D
from . import milkdrop3_ui as UI


class Item:
    def __init__(self, label, kind, **kw):
        self.label, self.kind = label, kind      # kind: sub, val, act
        self.__dict__.update(kw)


class EditMenu:
    def __init__(self, md, session):
        self.md, self.session = md, session
        self.stack = [('MilkDrop 3 - edit the preset (m)', self._root(), 0)]
        self.editing = None          # (item, value before)
        self.message = ''

    # ---------------------------------------------------------------- menus
    def _vals(self, params, prefix=''):
        out = []
        for p in params:
            out.append(Item(p['label'], 'val', p=p, key=prefix + p['key']))
        return out

    def _group(self, *titles):
        out = []
        for t, params in ED.PARAM_GROUPS:
            if t in titles:
                out += self._vals(params)
        return out

    def _root(self):
        return [
            Item('MOTION', 'sub', build=lambda: self._group('Motion')),
            Item('drawing: custom shapes', 'sub', build=lambda: self._objects('shape')),
            Item('drawing: custom waves', 'sub', build=lambda: self._objects('wave')),
            Item('drawing: simple waveform', 'sub', build=lambda: self._group('Simple waveform')),
            Item('drawing: borders, motion vectors', 'sub', build=lambda: self._group('Borders', 'Motion vectors')),
            Item('post-processing, misc.', 'sub',
                 build=lambda: self._group('Post-processing, misc.', 'MilkDrop 3: sound texture')),
            Item('edit ... code', 'sub', build=self._code_items),
            Item('do a preset mash-up', 'act', fn=self._mash),
        ]

    def _objects(self, kind):
        n = D.NUM_WAVES if kind == 'wave' else D.NUM_SHAPES
        out = []
        for i in range(n):
            out.append(Item('%s %d' % (kind, i), 'sub', build=(lambda i=i: self._object(kind, i)),
                            obj=(kind, i)))
        return out

    def _object(self, kind, i):
        props = ED.WAVE_PROPS if kind == 'wave' else ED.SHAPE_PROPS
        out = self._vals(props, '%scode_%d_' % (kind, i))
        parts = D.WAVE_PARTS if kind == 'wave' else D.SHAPE_PARTS
        for p, lab in parts:
            out.append(Item('edit %s code' % lab, 'act', fn=(lambda p=p: self._open_code('%s%d_%s' % (kind, i, p)))))
        out.append(Item('import from a list', 'sub', build=lambda: self._import_list(kind, i)))
        out.append(Item('export to a file', 'act', fn=lambda: self._export(kind, i)))
        return out

    def _import_list(self, kind, i):
        files = []
        for d in [UI.user_dir(kind + 's')] + self.md.object_dirs(kind):
            files += sorted(glob.glob(os.path.join(d, '*.' + kind)))
        if not files:
            return [Item('(no .%s files found)' % kind, 'act', fn=lambda: None)]
        return [Item(os.path.basename(f), 'act', fn=(lambda f=f: self._import(kind, i, f))) for f in files]

    def _code_items(self):
        out = []
        for sid in ('init', 'per_frame', 'per_vertex', 'common', 'bufA', 'bufB', 'bufC', 'bufD', 'warp', 'comp'):
            out.append(Item('edit %s' % D.SECTIONS[sid][1].lower().replace(' shader', ' shader'), 'act',
                            fn=(lambda s=sid: self._open_code(s))))
        return out

    # ---------------------------------------------------------------- actions
    def _open_code(self, sid):
        self.md.close_edit_menu()
        self.md.open_editor(section=sid)

    def _mash(self):
        self.md.close_edit_menu()
        self.md.open_mash()

    def _import(self, kind, i, path):
        try:
            txt = ED.read_text(path)
        except OSError as ex:
            self.message = str(ex)
            return
        if self.session.edit(lambda p: p.import_object(kind, i, txt), 'import'):
            self.session.apply()
            self.message = '%s %d: %s imported' % (kind, i, os.path.basename(path))
            self.back()

    def _export(self, kind, i):
        p = UI.unique_path(UI.user_dir(kind + 's'), '%s %s %d' % (self.session.name(), kind, i), '.' + kind)
        ED.write_text(p, self.session.cur().export_object(kind, i), self.session.enc())
        self.message = 'saved %s' % p

    # ---------------------------------------------------------------- values
    def _value(self, it):
        return ED.param_value(self.session.cur(), it.p, it.key)

    def _fmt(self, it):
        p = it.p
        v = self._value(it)
        if p['kind'] == 'b':
            return 'on' if v else 'off'
        if p['kind'] == 'e':
            return dict(p['items']).get(v, str(v))
        if p['kind'] == 'i':
            return str(int(v))
        return ('%.' + str(p['digits']) + 'f') % v

    def _set(self, it, v):
        p = it.p
        if p.get('reload'):
            self.session.edit(lambda part: part.set(it.key, v), 'menu:' + it.key)
            return
        if p['kind'] == 'b' and it.key.endswith('_enabled'):
            self.session.edit(lambda part: part.set(it.key, int(v)), 'menu:' + it.key)
            return
        self.session.set_value(it.key, v, label='menu:' + it.key)

    def _step(self, it, d, mult):
        p = it.p
        v = self._value(it)
        if p['kind'] == 'b':
            return self._set(it, 0 if v else 1)
        if p['kind'] == 'e':
            vals = [x for x, _ in p['items']]
            j = vals.index(v) if v in vals else 0
            return self._set(it, vals[(j + d) % len(vals)])
        step = p['step'] * mult
        nv = v + d * step
        if p['kind'] == 'i':
            nv = int(round(nv))
        else:
            nv = round(nv, p['digits'] + (1 if mult < 1 else 0))
        self._set(it, nv)

    # ---------------------------------------------------------------- keys
    def cur(self):
        title, items, sel = self.stack[-1]
        return items, sel

    def back(self):
        if len(self.stack) > 1:
            self.stack.pop()
            return True
        return False

    def key(self, k, shift=False):
        """True if the key was used; False closes nothing (the window decides)."""
        items, sel = self.cur()
        it = items[sel] if items else None
        if self.editing:
            ed, before = self.editing
            if k in (Gdk.KEY_Up, Gdk.KEY_KP_Up, Gdk.KEY_Down, Gdk.KEY_KP_Down):
                d = 1 if k in (Gdk.KEY_Up, Gdk.KEY_KP_Up) else -1
                self._step(ed, d, 0.1 if shift else 1.0)
            elif k in (Gdk.KEY_Page_Up, Gdk.KEY_Page_Down):
                self._step(ed, 1 if k == Gdk.KEY_Page_Up else -1, 10.0)
            elif k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter, Gdk.KEY_Right, Gdk.KEY_Left):
                self.editing = None              # keep the value
                if ed.p.get('reload') or ed.key.endswith('_enabled'):
                    self.session.apply()
            elif k == Gdk.KEY_Escape:
                self.editing = None              # cancel: the value before
                if self._value(ed) != before:
                    self._set(ed, before)
                    if ed.p.get('reload') or ed.key.endswith('_enabled'):
                        self.session.apply()
            else:
                return True
            return True
        if k in (Gdk.KEY_Up, Gdk.KEY_KP_Up):
            self._move(-1)
        elif k in (Gdk.KEY_Down, Gdk.KEY_KP_Down):
            self._move(1)
        elif k == Gdk.KEY_Page_Up:
            self._move(-10)
        elif k == Gdk.KEY_Page_Down:
            self._move(10)
        elif k in (Gdk.KEY_Right, Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            if it is None:
                return True
            if it.kind == 'sub':
                self.stack.append((it.label, it.build(), 0))
            elif it.kind == 'val':
                self.editing = (it, self._value(it))
            else:
                it.fn()
        elif k == Gdk.KEY_Left:
            self.back()
        elif k == Gdk.KEY_Escape:
            return False
        else:
            return False
        return True

    def _move(self, d):
        title, items, sel = self.stack[-1]
        if items:
            sel = max(0, min(len(items) - 1, sel + d))
        self.stack[-1] = (title, items, sel)

    # ---------------------------------------------------------------- drawing
    def path(self):
        return ' > '.join(t for t, _, _ in self.stack)

    def lines(self):
        """(text, colour) lines as drawn (also used by the tests)."""
        title, items, sel = self.stack[-1]
        out = [(self.path(), (1, 1, 0.6))]
        if self.editing:
            out.append(('Up/Down change, PgUp/PgDn faster, Shift slower, Enter keep, Esc cancel', (0.7, 0.7, 0.7)))
        else:
            out.append(('Up/Down choose, Right/Enter open, Left back, Esc close', (0.7, 0.7, 0.7)))
        n = len(items)
        top = max(0, min(sel - 9, n - 20))
        for j in range(top, min(n, top + 20)):
            it = items[j]
            mark = '>' if j == sel else ' '
            txt = it.label
            if it.kind == 'val':
                txt = '%-34s %s' % (it.label, self._fmt(it))
            elif it.kind == 'sub':
                if getattr(it, 'obj', None):
                    kind, i = it.obj
                    txt += '  (on)' if self.session.cur().object_enabled(kind, i) else ''
                txt += '  >'
            col = (1, 1, 1)
            if j == sel:
                col = (1.0, 0.45, 0.45) if self.editing else (0.55, 0.8, 1.0)
            out.append(('%s %s' % (mark, txt), col))
        if self.message:
            out.append(('', None))
            out.append((self.message, (0.6, 1.0, 0.6)))
        return out

    def draw(self, cr, w, h):
        size = max(10, min(15, int(h / 40)))
        ls = self.lines()
        UI.text_box(cr, [t for t, _ in ls], 14, 14, size, colours=[c for _, c in ls], bg=(0, 0, 0, 0.75),
                    max_w=w - 40)
