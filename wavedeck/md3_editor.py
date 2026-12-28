"""MilkDrop 3 preset editor (phase 5), in the spirit of MilkDrop 3's MilkPanel.

Opened from the MilkDrop 3 window (File > Edit preset, Ctrl+E), as its own window or docked at
the right of the picture.  Tabs: Code, Parameters, Waves/Shapes, Effects, Mash-up, Sprites.

The preset is edited as text (md3_presetdoc.PresetDoc): what is not changed stays byte for byte.
Ctrl+Enter applies the preset at once through md3_apply_edit(): the picture (feedback) and the
.milk3 buffers stay, errors come back with their exact line and are marked in the code.  Slider
changes go live through md3_set_preset_values() without reloading.

The session (EditSession) is shared with the m menu of the visualizer (md3_editmenu.py).
"""
import os
import re
import time

import gi
gi.require_version('Gtk', '3.0')
gi.require_version('Gdk', '3.0')
from gi.repository import Gtk, Gdk, GLib, Pango  # noqa: E402

try:
    if os.environ.get('WAVEDECK_NO_GTKSOURCE'):
        raise ImportError('disabled')
    gi.require_version('GtkSource', '4')
    from gi.repository import GtkSource  # noqa: E402
except (ValueError, ImportError):
    GtkSource = None

from . import md3_presetdoc as D  # noqa: E402
from . import md3_reference as R  # noqa: E402
from . import milkdrop3_ui as UI  # noqa: E402


def _b(s):
    return s.encode('utf-8', 'surrogateescape')


def _s(b):
    return (b or b'').decode('utf-8', 'surrogateescape')


def decode(data):
    """(text, encoding): UTF-8 if the bytes are UTF-8, else Latin-1 (old Windows presets): every
    byte stays a character, so the file is written back byte for byte and GTK can show it."""
    try:
        return data.decode('utf-8'), 'utf-8'
    except UnicodeDecodeError:
        return data.decode('latin-1'), 'latin-1'


def encode(text, enc='utf-8'):
    return text.encode(enc, 'replace' if enc == 'latin-1' else 'surrogateescape')


def read_preset(path):
    with open(path, 'rb') as f:
        return decode(f.read())


def read_text(path):
    return read_preset(path)[0]


def write_text(path, text, enc='utf-8'):
    tmp = path + '.wdtmp'
    with open(tmp, 'wb') as f:
        f.write(encode(text, enc))
    os.replace(tmp, path)


def new_doc(text_enc, path=None, name=None):
    text, enc = text_enc
    d = D.PresetDoc(text, path, name)
    d.encoding = enc
    return d


def label_safe(s):
    return (s or '').encode('utf-8', 'replace').decode('utf-8')


def in_user_dir(path):
    if not path:
        return False
    mine = os.path.realpath(UI.user_dir('presets'))
    return os.path.realpath(path).startswith(mine + os.sep)


# ====================================================================== session
class EditSession:
    """The preset being edited: document, undo / redo, apply, live values, errors."""

    def __init__(self, md):
        self.md = md
        self.doc = None
        self.part = 0              # .milk2: the part edited (0 = preset 1, 1 = preset 2)
        self.slot = 2              # the preset on screen that is edited (1 = preset 1 of a double)
        self.clean = None          # text at the last load / save
        self.undo_stack, self.redo_stack = [], []
        self._last_label, self._last_t = None, 0.0
        self.listeners = []
        self.errors = []           # [(section, line, message, full)]
        self.applying = False
        self._wait_serial = None
        self._apply_t = 0.0
        self._poll_id = 0
        self.own_serials = set()
        self.foreign = False       # the visualizer moved to another preset while this one is modified
        self.written = set()       # files written by the editor in this session (overwrite w/o asking)
        self.commit_hooks = []     # called before the document is used (code buffers)

    # ---------------------------------------------------------------- basics
    @property
    def lib(self):
        return self.md.lib

    @property
    def eng(self):
        return self.md.eng

    def notify(self, what, *args):
        for fn in list(self.listeners):
            try:
                fn(what, *args)
            except Exception as ex:          # a broken listener must not stop the others
                print('MilkDrop 3 editor:', ex)

    def commit(self):
        for fn in self.commit_hooks:
            fn()

    def text(self):
        self.commit()
        return self.doc.text() if self.doc else ''

    def modified(self):
        return self.doc is not None and self.doc.text() != self.clean

    def cur(self):
        return self.doc.part(self.part)

    def enc(self):
        return getattr(self.doc, 'encoding', 'utf-8') if self.doc else 'utf-8'

    def name(self):
        if self.doc and self.doc.path:
            return label_safe(os.path.splitext(os.path.basename(self.doc.path))[0])
        return (self.doc.name if self.doc else None) or 'untitled'

    def double_shown(self):
        return bool(self.eng) and bool(self.lib.md3_get_double_shown(self.eng))

    def target_slot(self):
        if self.doc and self.doc.double:
            return self.part + 1
        return self.slot if self.double_shown() else 2

    # ---------------------------------------------------------------- loading
    def load_current(self, slot=None, source='auto', keep_undo=False):
        """The preset on screen: its file (byte-exact), or what the engine shows (source='screen',
        or when there is no file: mash-ups, new presets)."""
        lib, e = self.lib, self.eng
        if not e:
            return False
        shown = self.double_shown()
        slot = 2 if (slot is None or not shown) else slot
        path = _s(lib.md3_get_slot_path(e, slot)) if shown else _s(lib.md3_get_preset_path(e))
        if shown and slot == 1 and not path:
            path = ''
        te, part = None, 0
        if source != 'screen' and path and os.path.isfile(path):
            try:
                te = read_preset(path)
            except OSError:
                te = None
        if te is not None:
            doc = new_doc(te, path)
        else:
            # what the engine shows (in double mode: the pair, as a .milk2)
            doc = new_doc(decode(lib.md3_export_preset(e, 2) or b''), None, label_safe(_s(lib.md3_get_preset_name(e))))
        part = (slot - 1) if doc.double else 0
        self.set_doc(doc, part=part, slot=slot, clean=doc.text(), keep_undo=keep_undo)
        return True

    def load_file(self, path):
        doc = new_doc(read_preset(path), path)
        self.set_doc(doc, part=1 if doc.double else 0, slot=2, clean=doc.text())

    def set_doc(self, doc, part=0, slot=2, clean=None, keep_undo=False):
        self.doc = doc
        self.part = part
        self.slot = slot
        self.clean = clean
        self.errors = []
        self.foreign = False
        self._last_label = None
        if not keep_undo:
            self.undo_stack, self.redo_stack = [], []
        self.notify('doc')

    # ---------------------------------------------------------------- undo
    def checkpoint(self, label=None):
        """Call before a change. Changes with the same label within 1.5 s are one undo step."""
        if not self.doc:
            return
        now = time.monotonic()
        if label and label == self._last_label and now - self._last_t < 1.5:
            self._last_t = now
            return
        self._last_label, self._last_t = label, now
        self.undo_stack.append((self.doc.text(), self.part))
        del self.undo_stack[:-200]
        self.redo_stack = []

    def _restore(self, entry):
        text, part = entry
        path, name, enc = self.doc.path, self.doc.name, self.enc()
        self.doc = D.PresetDoc(text, path, name)
        self.doc.encoding = enc
        self.part = part
        self._last_label = None
        self.notify('doc')
        self.apply()

    def undo(self):
        self.commit()
        if not self.undo_stack:
            return False
        self.redo_stack.append((self.doc.text(), self.part))
        self._restore(self.undo_stack.pop())
        return True

    def redo(self):
        self.commit()
        if not self.redo_stack:
            return False
        self.undo_stack.append((self.doc.text(), self.part))
        self._restore(self.redo_stack.pop())
        return True

    def revert(self):
        if not self.doc or not self.doc.path or not os.path.isfile(self.doc.path):
            return False
        self.checkpoint()
        doc = new_doc(read_preset(self.doc.path), self.doc.path)
        self.doc = doc
        self.part = min(self.part, len(doc.parts) - 1)
        self.clean = doc.text()
        self._last_label = None
        self.notify('doc')
        self.apply()
        return True

    # ---------------------------------------------------------------- changes
    def set_value(self, key, value, live=True, label=None):
        """A value of the edited preset; live = straight to the running preset (no reload)."""
        if not self.doc:
            return False
        p = self.cur()
        sval = value if isinstance(value, str) else D.format_value(key, value)
        if p.get(key) == sval:
            return False
        self.checkpoint(label or ('value:' + key))
        p.set(key, sval)
        if live and self.eng:
            self.lib.md3_set_preset_values(self.eng, encode('%s=%s' % (key, sval), self.enc()), self.target_slot())
        self.notify('values', key)
        return True

    def set_code(self, section, text, label=None):
        if not self.doc:
            return False
        sid, _, prefix, bt, _ = D.SECTIONS[section]
        p = self.cur()
        if p.get_code(prefix, bt) == text and (text or not p.has_code(prefix)):
            return False
        self.checkpoint(label or ('code:' + section))
        p.set_code(prefix, text, bt)
        self.notify('code', section)
        return True

    def edit(self, fn, label=None):
        """Any other change: fn(part) -> True if it changed something."""
        if not self.doc:
            return False
        before = self.doc.text()
        n = len(self.undo_stack)
        self.checkpoint(label)
        if not fn(self.cur()) or self.doc.text() == before:
            if len(self.undo_stack) > n:
                self.undo_stack.pop()
            return False
        self.notify('doc')
        return True

    # ---------------------------------------------------------------- apply
    def apply(self):
        """The edited preset replaces the one on screen (no blend; feedback and buffers stay)."""
        if not self.doc or not self.eng:
            return False
        self.commit()
        lib, e = self.lib, self.eng
        doc = self.doc
        if doc.double and self.double_shown():
            text, slot = doc.part_text(self.part), self.part + 1
        elif doc.double:
            text, slot = doc.text(), 2
        else:
            text, slot = doc.text(), self.target_slot()
        self._wait_serial = lib.md3_get_preset_serial(e)
        self._apply_t = time.monotonic()
        self.applying = True
        self.errors = []
        ok = lib.md3_apply_edit(e, encode(text, self.enc()), _b(self.name()), _b(doc.path or ''), slot)
        if not ok:
            self.applying = False
            return False
        if self._poll_id:
            GLib.source_remove(self._poll_id)
        self._poll_id = GLib.timeout_add(60, self._poll)
        self.notify('applying')
        return True

    def _poll(self):
        lib, e = self.lib, self.eng
        if not e:
            self._poll_id = 0
            return False
        s = lib.md3_get_preset_serial(e)
        if (lib.md3_load_pending(e) or s == self._wait_serial) and time.monotonic() - self._apply_t < 20:
            return True
        self._poll_id = 0
        self.applying = False
        self.own_serials.add(s)
        self.errors = D.parse_errors(_s(lib.md3_get_preset_errors(e)))
        self.foreign = False
        self.notify('applied', self.errors)
        return False

    def preset_changed(self, serial):
        """The visualizer shows another preset (called by the MilkDrop 3 window)."""
        if serial in self.own_serials or self.applying:
            return
        if self.doc is None:
            return
        if self.modified():
            self.foreign = True
            self.notify('foreign')
        else:
            self.load_current(self.slot if self.double_shown() else 2)

    # ---------------------------------------------------------------- saving
    def formats(self):
        if self.doc and self.doc.double:
            return [('auto', 'Auto (.milk2)'), ('.milk2', '.milk2 (double preset)'),
                    ('part1', '.milk (preset 1 only)'), ('part2', '.milk (preset 2 only)')]
        return [('auto', 'Auto (%s)' % (self.doc.auto_ext() if self.doc else '.milk')),
                ('.milk', '.milk (MilkDrop 2)'), ('.milk3', '.milk3 (MilkDrop 3.40)')]

    def save_text(self, fmt='auto'):
        """(text, extension) for a format of formats()."""
        self.commit()
        doc = self.doc
        if fmt in ('part1', 'part2'):
            return doc.part_text(0 if fmt == 'part1' else 1), '.milk'
        if fmt == 'auto':
            return doc.text(), doc.auto_ext()
        if fmt == '.milk2' and not doc.double:
            fmt = doc.auto_ext()
        return doc.text(), fmt

    def write(self, path, fmt='auto'):
        text, _ = self.save_text(fmt)
        text = UI.fix_sprite_paths(text)
        write_text(path, text, self.enc())
        self.written.add(os.path.realpath(path))
        if fmt in ('part1', 'part2'):
            return path
        if text != self.doc.text():
            enc = self.enc()
            self.doc = D.PresetDoc(text, path)
            self.doc.encoding = enc
            self.notify('doc')
        self.doc.path = path
        self.clean = self.doc.text()
        self.notify('saved', path)
        return path


# ====================================================================== code views
def _rgba(s):
    c = Gdk.RGBA()
    c.parse(s)
    return c


_LM = None


def language(lang):
    """The GtkSourceView language for 'eel' / 'hlsl' (generated .lang files)."""
    global _LM
    if GtkSource is None:
        return None
    if _LM is None:
        folder = R.write_language_files(os.path.join(
            os.environ.get('XDG_CACHE_HOME') or os.path.join(os.path.expanduser('~'), '.cache'),
            'wavedeck', 'md3', 'lang'))
        _LM = GtkSource.LanguageManager()
        _LM.set_search_path([folder] + list(GtkSource.LanguageManager.get_default().get_search_path()))
    return _LM.get_language('milkdrop-' + lang)


def style_scheme():
    if GtkSource is None:
        return None
    sm = GtkSource.StyleSchemeManager.get_default()
    for sid in ('oblivion', 'cobalt', 'solarized-dark', 'classic'):
        sc = sm.get_scheme(sid)
        if sc:
            return sc
    return None


class FallbackHighlighter:
    """Our own colouring and line numbers for a plain Gtk.TextView (without GtkSourceView)."""
    STYLES = {'comment': '#8a9a8a', 'number': '#e0a060', 'keyword': '#80b0ff', 'type': '#70d0c0',
              'function': '#f0d070', 'special': '#e080e0', 'variable': '#c0c0ff', 'preprocessor': '#c09060'}

    def __init__(self, view, lang):
        self.view, self.buf, self.lang = view, view.get_buffer(), lang
        for name, col in self.STYLES.items():
            self.buf.create_tag('hl-' + name, foreground=col)
        if lang == 'eel':
            groups = [('function', R.EEL_FUNCS), ('special', R.Q_VARS + R.T_VARS + R.MD3_EXTRA),
                      ('variable', R.PER_FRAME + R.PER_VERTEX + R.COMMON_RO + R.WAVE_POINT + R.SHAPE_FRAME)]
        else:
            groups = [('keyword', R.HLSL_KEYWORDS), ('type', R.HLSL_TYPES), ('function', R.HLSL_FUNCS),
                      ('special', R.SAMPLERS), ('variable', R.HLSL_VARS)]
        self.words = {}
        for style, words in groups:
            for w in words:
                self.words.setdefault(w, style)
        self.rx = re.compile(r'(?P<comment>//[^\n]*|\\\\[^\n]*|/\*.*?(\*/|\Z))|(?P<pre>^[ \t]*#[^\n]*)|'
                             r'(?P<number>(?<![\w.])(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?[fF]?)|(?P<word>[A-Za-z_][\w.]*)',
                             re.S | re.M)
        self._id = 0
        self.buf.connect('changed', lambda *a: self.queue())
        view.set_border_window_size(Gtk.TextWindowType.LEFT, 44)
        view.connect('draw', self._draw_numbers)
        self.queue()

    def queue(self):
        if not self._id:
            self._id = GLib.timeout_add(120, self.run)

    def run(self):
        self._id = 0
        b = self.buf
        s, e = b.get_bounds()
        for name in self.STYLES:
            b.remove_tag_by_name('hl-' + name, s, e)
        text = b.get_text(s, e, True)
        for m in self.rx.finditer(text):
            kind = m.lastgroup
            if kind == 'word':
                st = self.words.get(m.group(0))
                if not st:
                    continue
            elif kind == 'pre':
                st = 'preprocessor'
            else:
                st = kind
            a, z = b.get_iter_at_offset(m.start()), b.get_iter_at_offset(m.end())
            b.apply_tag_by_name('hl-' + st, a, z)
        return False

    def _draw_numbers(self, view, cr):
        win = view.get_window(Gtk.TextWindowType.LEFT)
        if not win or not Gtk.cairo_should_draw_window(cr, win):
            return False
        Gtk.cairo_transform_to_window(cr, view, win)
        rect = view.get_visible_rect()
        it, _ = view.get_line_at_y(rect.y)
        lay = view.create_pango_layout('')
        cr.set_source_rgb(0.55, 0.6, 0.65)
        while True:
            y, h = view.get_line_yrange(it)
            if y > rect.y + rect.height:
                break
            _, wy = view.buffer_to_window_coords(Gtk.TextWindowType.LEFT, 0, y)
            lay.set_text(str(it.get_line() + 1), -1)
            tw, _ = lay.get_pixel_size()
            cr.move_to(40 - tw, wy)
            from gi.repository import PangoCairo
            PangoCairo.show_layout(cr, lay)
            if not it.forward_line():
                break
        return False


def make_code_view(lang):
    """(view, buffer) for 'eel' / 'hlsl': GtkSourceView if present, else a TextView with our
    own highlighter."""
    if GtkSource is not None:
        buf = GtkSource.Buffer()
        lg = language(lang)
        if lg:
            buf.set_language(lg)
        sc = style_scheme()
        if sc:
            buf.set_style_scheme(sc)
        buf.set_highlight_matching_brackets(True)
        view = GtkSource.View.new_with_buffer(buf)
        view.set_show_line_numbers(True)
        view.set_highlight_current_line(True)
        view.set_auto_indent(True)
        view.set_tab_width(4)
        view.set_show_line_marks(True)
        attrs = GtkSource.MarkAttributes()
        attrs.set_background(_rgba('rgba(220,40,40,0.35)'))
        attrs.set_icon_name('dialog-error')
        view.set_mark_attributes('md3-error', attrs, 10)
    else:
        buf = Gtk.TextBuffer()
        view = Gtk.TextView.new_with_buffer(buf)
        view._hl = FallbackHighlighter(view, lang)
        view.get_style_context().add_class('wd-md3-code-plain')
    view.set_monospace(True)
    view.set_wrap_mode(Gtk.WrapMode.NONE)
    view.set_left_margin(4)
    buf.create_tag('md3-error-line', underline=Pango.Underline.ERROR, paragraph_background='#5a1f1f')
    return view, buf


def buffer_set_text(buf, text):
    """Replaces the text without an undo step (a reload, not an edit)."""
    if GtkSource is not None and isinstance(buf, GtkSource.Buffer):
        buf.begin_not_undoable_action()
        buf.set_text(text)
        buf.end_not_undoable_action()
    else:
        buf.set_text(text)
    buf.place_cursor(buf.get_start_iter())
    buf.set_modified(False)


def buffer_text(buf):
    s, e = buf.get_bounds()
    return buf.get_text(s, e, True)


def mark_error(view, buf, line, on=True):
    s, e = buf.get_bounds()
    buf.remove_tag_by_name('md3-error-line', s, e)
    if GtkSource is not None and isinstance(buf, GtkSource.Buffer):
        buf.remove_source_marks(s, e, 'md3-error')
    if not on or line <= 0 or line > buf.get_line_count():
        return
    it = buf.get_iter_at_line(line - 1)
    end = it.copy()
    if not end.ends_line():
        end.forward_to_line_end()
    buf.apply_tag_by_name('md3-error-line', it, end)
    if GtkSource is not None and isinstance(buf, GtkSource.Buffer):
        buf.create_source_mark(None, 'md3-error', it)
    buf.place_cursor(it)
    view.scroll_to_iter(it, 0.2, True, 0.0, 0.3)


def error_line_marked(buf):
    """The 1-based line that carries the error mark, or 0 (tests)."""
    tag = buf.get_tag_table().lookup('md3-error-line')
    it = buf.get_start_iter()
    while True:
        if it.has_tag(tag):
            return it.get_line() + 1
        if not it.forward_line():
            return 0


class Completion:
    """Ctrl+Space: a popover with the MilkDrop names that start with the word at the cursor."""

    def __init__(self, view):
        self.view = view
        self.pop = Gtk.Popover.new(view)
        self.pop.set_modal(False)
        self.pop.set_position(Gtk.PositionType.BOTTOM)
        self.store = Gtk.ListStore(str, str)
        self.tree = Gtk.TreeView(model=self.store, headers_visible=False)
        for i, (title, w) in enumerate((('name', 1), ('kind', 0))):
            r = Gtk.CellRendererText()
            if i == 1:
                r.set_property('foreground', '#888')
            col = Gtk.TreeViewColumn(title, r, text=i)
            col.set_expand(bool(w))
            self.tree.append_column(col)
        self.tree.connect('row-activated', lambda *a: self.accept())
        sw = Gtk.ScrolledWindow()
        sw.set_size_request(300, 220)
        sw.add(self.tree)
        self.pop.add(sw)
        sw.show_all()
        self.word_start = None

    def visible(self):
        return self.pop.get_visible()

    def _word(self):
        buf = self.view.get_buffer()
        it = buf.get_iter_at_mark(buf.get_insert())
        st = it.copy()
        while not st.starts_line():
            p = st.copy()
            p.backward_char()
            c = p.get_char()
            if c.isalnum() or c in '_.':
                st = p
            else:
                break
        return st, it, buf.get_text(st, it, True)

    def show(self, section, lang):
        st, it, word = self._word()
        cands = R.completions(section, lang)
        low = word.lower()
        seen = set()
        rows = []
        for name, kind in cands:
            if name in seen:
                continue
            if name.lower().startswith(low):
                rows.append((name, kind))
                seen.add(name)
        rows.sort(key=lambda r: (r[0].lower() != low, r[0].lower()))
        self.store.clear()
        for r in rows[:400]:
            self.store.append(list(r))
        if not rows:
            self.hide()
            return 0
        self.word_start = self.view.get_buffer().create_mark(None, st, True)
        rect = self.view.get_iter_location(it)
        x, y = self.view.buffer_to_window_coords(Gtk.TextWindowType.WIDGET, rect.x, rect.y)
        r = Gdk.Rectangle()
        r.x, r.y, r.width, r.height = x, y, 1, rect.height
        self.pop.set_pointing_to(r)
        self.tree.get_selection().select_path(Gtk.TreePath.new_first())
        self.pop.popup()
        if len(rows) == 1 and word:
            self.accept()
        return len(rows)

    def hide(self):
        self.pop.popdown()

    def move(self, d):
        model, it = self.tree.get_selection().get_selected()
        n = len(self.store)
        i = (model.get_path(it).get_indices()[0] if it else -1) + d
        i = max(0, min(n - 1, i))
        p = Gtk.TreePath.new_from_indices([i])
        self.tree.get_selection().select_path(p)
        self.tree.scroll_to_cell(p, None, False, 0, 0)

    def accept(self):
        model, it = self.tree.get_selection().get_selected()
        if it is None or self.word_start is None:
            self.hide()
            return
        name = model[it][0]
        buf = self.view.get_buffer()
        st = buf.get_iter_at_mark(self.word_start)
        end = buf.get_iter_at_mark(buf.get_insert())
        buf.begin_user_action()
        buf.delete(st, end)
        buf.insert_at_cursor(name)
        buf.end_user_action()
        buf.delete_mark(self.word_start)
        self.word_start = None
        self.hide()

    def key(self, k):
        """Keys while the list is open; True if used."""
        if not self.visible():
            return False
        if k in (Gdk.KEY_Up, Gdk.KEY_KP_Up):
            self.move(-1)
        elif k in (Gdk.KEY_Down, Gdk.KEY_KP_Down):
            self.move(1)
        elif k in (Gdk.KEY_Page_Up,):
            self.move(-8)
        elif k in (Gdk.KEY_Page_Down,):
            self.move(8)
        elif k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter, Gdk.KEY_Tab):
            self.accept()
        elif k == Gdk.KEY_Escape:
            self.hide()
        else:
            return False
        return True


# ====================================================================== parameters
TARGETS = [(0, 'Normal (after the warp)'), (1, 'Buffer A'), (2, 'Buffer B'), (3, 'Buffer C'), (4, 'Buffer D'),
           (5, 'Comp only'), (6, 'Top (over the picture)')]
WAVE_MODES = [(0, '0 circle'), (1, '1 x/y scope'), (2, '2 spiro'), (3, '3 spiro (volume)'), (4, '4 derivative line'),
              (5, '5 explosive hash'), (6, '6 line'), (7, '7 double line')]
ECHO_ORIENT = [(0, '0 normal'), (1, '1 flip left-right'), (2, '2 flip up-down'), (3, '3 flip both')]
PS_VERSIONS = [(0, 'none (MilkDrop 1)'), (2, '2 (ps_2_0)'), (3, '3 (ps_2_x)'), (4, '4 (ps_3_0)')]


def F(key, label, lo, hi, step, default, digits=None):
    return {'key': key, 'label': label, 'kind': 'f', 'min': lo, 'max': hi, 'step': step, 'default': default,
            'digits': digits if digits is not None else (5 if step < 0.001 else 3 if step < 0.1 else 2)}


def I(key, label, lo, hi, default):
    return {'key': key, 'label': label, 'kind': 'i', 'min': lo, 'max': hi, 'step': 1, 'default': default}


def B(key, label, default=0):
    return {'key': key, 'label': label, 'kind': 'b', 'default': default}


def E(key, label, items, default=0, reload=False):
    return {'key': key, 'label': label, 'kind': 'e', 'items': items, 'default': default, 'reload': reload}


# the groups of MilkDrop's m menu (MOTION, simple waveform, borders, motion vectors, post-processing)
PARAM_GROUPS = [
    ('Motion', [
        F('zoom', 'Zoom', 0.5, 2.0, 0.001, 1.0), F('fZoomExponent', 'Zoom exponent', 0.25, 4.0, 0.01, 1.0),
        F('rot', 'Rotation', -1.0, 1.0, 0.001, 0.0), F('warp', 'Warp amount', 0.0, 5.0, 0.01, 1.0),
        F('fWarpScale', 'Warp scale', 0.1, 10.0, 0.01, 1.0), F('fWarpAnimSpeed', 'Warp speed', 0.0, 5.0, 0.01, 1.0),
        F('cx', 'Centre x', 0.0, 1.0, 0.01, 0.5), F('cy', 'Centre y', 0.0, 1.0, 0.01, 0.5),
        F('dx', 'Push x', -1.0, 1.0, 0.001, 0.0), F('dy', 'Push y', -1.0, 1.0, 0.001, 0.0),
        F('sx', 'Stretch x', 0.5, 2.0, 0.001, 1.0), F('sy', 'Stretch y', 0.5, 2.0, 0.001, 1.0),
        B('bTexWrap', 'Wrap at the edges', 1), B('bDarkenCenter', 'Darken the centre'),
    ]),
    ('Simple waveform', [
        E('nWaveMode', 'Type', WAVE_MODES), F('fWaveAlpha', 'Opacity', 0.0, 2.0, 0.01, 0.8),
        F('fWaveScale', 'Size', 0.0, 10.0, 0.01, 1.0), F('fWaveSmoothing', 'Smoothing', 0.0, 0.9, 0.01, 0.75),
        F('fWaveParam', 'Mystery parameter', -1.0, 1.0, 0.01, 0.0),
        F('wave_r', 'Red', 0.0, 1.0, 0.01, 1.0), F('wave_g', 'Green', 0.0, 1.0, 0.01, 1.0),
        F('wave_b', 'Blue', 0.0, 1.0, 0.01, 1.0),
        F('wave_x', 'Position x', 0.0, 1.0, 0.01, 0.5), F('wave_y', 'Position y', 0.0, 1.0, 0.01, 0.5),
        B('bWaveDots', 'Dots'), B('bWaveThick', 'Thick'), B('bAdditiveWaves', 'Additive'),
        B('bMaximizeWaveColor', 'Maximize the colour', 1), B('bModWaveAlphaByVolume', 'Opacity follows the volume'),
        F('fModWaveAlphaStart', 'Volume: from', 0.0, 2.0, 0.01, 0.75),
        F('fModWaveAlphaEnd', 'Volume: to', 0.0, 2.0, 0.01, 0.95),
        F('fWaveThickness', 'Thickness, smooth (MilkDrop 3)', 0.0, 20.0, 0.1, 0.0),
        E('nWaveTarget', 'Draw into (MilkDrop 3)', TARGETS),
    ]),
    ('Borders', [
        F('ob_size', 'Outer size', 0.0, 0.5, 0.001, 0.01), F('ob_r', 'Outer red', 0.0, 1.0, 0.01, 0.0),
        F('ob_g', 'Outer green', 0.0, 1.0, 0.01, 0.0), F('ob_b', 'Outer blue', 0.0, 1.0, 0.01, 0.0),
        F('ob_a', 'Outer opacity', 0.0, 1.0, 0.01, 0.0),
        F('ib_size', 'Inner size', 0.0, 0.5, 0.001, 0.01), F('ib_r', 'Inner red', 0.0, 1.0, 0.01, 0.25),
        F('ib_g', 'Inner green', 0.0, 1.0, 0.01, 0.25), F('ib_b', 'Inner blue', 0.0, 1.0, 0.01, 0.25),
        F('ib_a', 'Inner opacity', 0.0, 1.0, 0.01, 0.0),
    ]),
    ('Motion vectors', [
        F('nMotionVectorsX', 'Count x', 0.0, 64.0, 1.0, 12.0, 0), F('nMotionVectorsY', 'Count y', 0.0, 48.0, 1.0, 9.0, 0),
        F('mv_dx', 'Offset x', -1.0, 1.0, 0.01, 0.0), F('mv_dy', 'Offset y', -1.0, 1.0, 0.01, 0.0),
        F('mv_l', 'Length', 0.0, 5.0, 0.01, 0.9), F('mv_r', 'Red', 0.0, 1.0, 0.01, 1.0),
        F('mv_g', 'Green', 0.0, 1.0, 0.01, 1.0), F('mv_b', 'Blue', 0.0, 1.0, 0.01, 1.0),
        F('mv_a', 'Opacity', 0.0, 1.0, 0.01, 0.0),
    ]),
    ('Post-processing, misc.', [
        F('fDecay', 'Decay', 0.0, 1.0, 0.001, 0.98), F('fGammaAdj', 'Gamma', 0.0, 8.0, 0.01, 2.0),
        F('fVideoEchoZoom', 'Echo zoom', 0.0, 4.0, 0.01, 2.0), F('fVideoEchoAlpha', 'Echo opacity', 0.0, 1.0, 0.01, 0.0),
        E('nVideoEchoOrientation', 'Echo orientation', ECHO_ORIENT),
        B('bBrighten', 'Brighten'), B('bDarken', 'Darken'), B('bSolarize', 'Solarize'), B('bInvert', 'Invert'),
        B('bRedBlueStereo', 'Red/blue stereo'),
        F('fShader', 'Hue shader', 0.0, 1.0, 0.01, 0.0),
        F('b1n', 'Blur 1 min', 0.0, 1.0, 0.01, 0.0), F('b1x', 'Blur 1 max', 0.0, 1.0, 0.01, 1.0),
        F('b2n', 'Blur 2 min', 0.0, 1.0, 0.01, 0.0), F('b2x', 'Blur 2 max', 0.0, 1.0, 0.01, 1.0),
        F('b3n', 'Blur 3 min', 0.0, 1.0, 0.01, 0.0), F('b3x', 'Blur 3 max', 0.0, 1.0, 0.01, 1.0),
        F('b1ed', 'Blur 1 edge darken', 0.0, 1.0, 0.01, 0.25),
        E('PSVERSION_WARP', 'Warp shader version', PS_VERSIONS, 2, reload=True),
        E('PSVERSION_COMP', 'Comp shader version', PS_VERSIONS, 2, reload=True),
    ]),
    ('MilkDrop 3: sound texture', [
        F('FFTAttack', 'FFT attack', 0.0, 1.0, 0.01, 0.5), F('FFTDecay', 'FFT decay', 0.0, 1.0, 0.01, 0.5),
        F('FFTPeak', 'FFT peak', 0.0, 1.0, 0.01, 0.5), F('FFTPeakHold', 'FFT peak hold', 0.0, 1.0, 0.01, 0.75),
    ]),
]
PARAMS = {p['key']: p for _, g in PARAM_GROUPS for p in g}

WAVE_PROPS = [B('enabled', 'Enabled'), I('samples', 'Samples', 2, 512, 512), I('sep', 'Separation', 0, 256, 0),
              B('bSpectrum', 'Spectrum'), B('bUseDots', 'Dots'), B('bDrawThick', 'Thick'), B('bAdditive', 'Additive'),
              F('scaling', 'Scaling', 0.0, 10.0, 0.01, 1.0), F('smoothing', 'Smoothing', 0.0, 1.0, 0.01, 0.5),
              F('r', 'Red', 0, 1, 0.01, 1.0), F('g', 'Green', 0, 1, 0.01, 1.0), F('b', 'Blue', 0, 1, 0.01, 1.0),
              F('a', 'Opacity', 0, 1, 0.01, 1.0), F('thickness', 'Thickness (MilkDrop 3)', 0.0, 20.0, 0.1, 0.0),
              E('target', 'Draw into (MilkDrop 3)', TARGETS)]
SHAPE_PROPS = [B('enabled', 'Enabled'), I('sides', 'Sides', 3, 100, 4), B('additive', 'Additive'),
               B('thickOutline', 'Thick outline'), B('textured', 'Textured'), I('num_inst', 'Instances', 1, 1024, 1),
               F('x', 'x', 0, 1, 0.01, 0.5), F('y', 'y', 0, 1, 0.01, 0.5), F('rad', 'Radius', 0, 2, 0.01, 0.1),
               F('ang', 'Angle', 0, 6.2832, 0.01, 0.0), F('tex_ang', 'Texture angle', 0, 6.2832, 0.01, 0.0),
               F('tex_zoom', 'Texture zoom', 0.01, 10, 0.01, 1.0),
               F('r', 'Red', 0, 1, 0.01, 1.0), F('g', 'Green', 0, 1, 0.01, 0.0), F('b', 'Blue', 0, 1, 0.01, 0.0),
               F('a', 'Opacity', 0, 1, 0.01, 1.0), F('r2', 'Edge red', 0, 1, 0.01, 0.0),
               F('g2', 'Edge green', 0, 1, 0.01, 1.0), F('b2', 'Edge blue', 0, 1, 0.01, 0.0),
               F('a2', 'Edge opacity', 0, 1, 0.01, 0.0), F('border_r', 'Border red', 0, 1, 0.01, 1.0),
               F('border_g', 'Border green', 0, 1, 0.01, 1.0), F('border_b', 'Border blue', 0, 1, 0.01, 1.0),
               F('border_a', 'Border opacity', 0, 1, 0.01, 0.1), E('target', 'Draw into (MilkDrop 3)', TARGETS)]


def param_value(part, p, key=None):
    key = key or p['key']
    v = part.get(key)
    if v is None:
        return p['default']
    if p['kind'] in ('i', 'b', 'e'):
        return int(round(part.get_float(key, p['default'])))
    return part.get_float(key, p['default'])


def fine_step_keys(widget, adj, step):
    """Shift + arrows / wheel: 1/10 of the step (MilkDrop's 'change slowly')."""
    def on_key(w, ev):
        if not (ev.state & Gdk.ModifierType.SHIFT_MASK):
            return False
        d = {Gdk.KEY_Up: 1, Gdk.KEY_Right: 1, Gdk.KEY_Down: -1, Gdk.KEY_Left: -1}.get(ev.keyval)
        if d is None:
            return False
        adj.set_value(adj.get_value() + d * step * 0.1)
        return True

    def on_scroll(w, ev):
        if not (ev.state & Gdk.ModifierType.SHIFT_MASK):
            return False
        ok, dx, dy = ev.get_scroll_deltas()
        d = 1 if ev.direction == Gdk.ScrollDirection.UP else -1 if ev.direction == Gdk.ScrollDirection.DOWN else \
            (-1 if dy > 0 else 1)
        adj.set_value(adj.get_value() + d * step * 0.1)
        return True
    widget.connect('key-press-event', on_key)
    widget.connect('scroll-event', on_scroll)


class ParamGrid(Gtk.Grid):
    """Rows of sliders / spin buttons / check boxes / lists for parameter definitions.
    get(p) -> value; set(p, value) is called on changes."""

    def __init__(self, params, getter, setter):
        super().__init__(column_spacing=8, row_spacing=2, margin=6)
        self.params, self.getter, self.setter = params, getter, setter
        self.widgets = {}
        self._sync = False
        row = 0
        for p in params:
            lab = Gtk.Label(label=p['label'], xalign=0)
            self.attach(lab, 0, row, 1, 1)
            k = p['kind']
            if k in ('f', 'i'):
                adj = Gtk.Adjustment(value=p['default'], lower=p['min'], upper=p['max'], step_increment=p['step'],
                                     page_increment=p['step'] * 10)
                sc = Gtk.Scale(orientation=Gtk.Orientation.HORIZONTAL, adjustment=adj, draw_value=False, hexpand=True)
                sc.set_size_request(180, -1)
                digits = 0 if k == 'i' else p['digits']
                sp = Gtk.SpinButton(adjustment=adj, digits=digits, numeric=True, width_chars=8)
                fine_step_keys(sc, adj, p['step'])
                fine_step_keys(sp, adj, p['step'])
                adj.connect('value-changed', self._changed, p)
                rst = Gtk.Button(label='\u21ba', relief=Gtk.ReliefStyle.NONE)
                rst.set_tooltip_text('Back to the MilkDrop default (%g)' % p['default'])
                rst.connect('clicked', lambda b, a=adj, p=p: a.set_value(p['default']))
                self.attach(sc, 1, row, 1, 1)
                self.attach(sp, 2, row, 1, 1)
                self.attach(rst, 3, row, 1, 1)
                self.widgets[p['key']] = adj
            elif k == 'b':
                cb = Gtk.CheckButton()
                cb.connect('toggled', self._changed, p)
                self.attach(cb, 1, row, 1, 1)
                self.widgets[p['key']] = cb
            else:
                combo = Gtk.ComboBoxText()
                for v, label in p['items']:
                    combo.append(str(v), label)
                combo.connect('changed', self._changed, p)
                self.attach(combo, 1, row, 2, 1)
                self.widgets[p['key']] = combo
            row += 1

    def _changed(self, w, p):
        if self._sync:
            return
        k = p['kind']
        if k == 'b':
            v = 1 if w.get_active() else 0
        elif k == 'e':
            aid = w.get_active_id()
            if aid is None:
                return
            v = int(aid)
        elif k == 'i':
            v = int(round(w.get_value()))
        else:
            v = round(w.get_value(), p['digits'])
        self.setter(p, v)

    def refresh(self):
        self._sync = True
        try:
            for p in self.params:
                w = self.widgets[p['key']]
                v = self.getter(p)
                if p['kind'] in ('f', 'i'):
                    # a value outside the range widens it: never clamp (and write back) a preset value
                    if v < w.get_lower():
                        w.set_lower(v)
                    if v > w.get_upper():
                        w.set_upper(v)
                    w.set_value(v)
                elif p['kind'] == 'b':
                    w.set_active(bool(v))
                else:
                    if not w.set_active_id(str(v)):
                        w.append(str(v), str(v))
                        w.set_active_id(str(v))
        finally:
            self._sync = False


# ====================================================================== the panel
CODE_TREE = [
    ('Preset equations', ['init', 'per_frame', 'per_vertex']),
    ('MilkDrop 3.40 (.milk3)', ['common', 'bufA', 'bufB', 'bufC', 'bufD']),
    ('Shaders', ['warp', 'comp']),
]


class EditorPanel(Gtk.Box):
    def __init__(self, md, session):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        self.md, self.session = md, session
        self.views = {}            # section -> (view, buffer)
        self.section = 'per_frame'
        self._sync = False
        self._fx_id = 0
        self._sp_id = 0
        self.get_style_context().add_class('wd-md3-editor')
        self._build_toolbar()
        self.nb = Gtk.Notebook()
        self.nb.set_scrollable(True)
        self.pack_start(self.nb, True, True, 0)
        self._build_code_tab()
        self._build_params_tab()
        self._build_objects_tab()
        self._build_effects_tab()
        self._build_mash_tab()
        self._build_sprites_tab()
        self.status = Gtk.Label(xalign=0, margin=4, ellipsize=Pango.EllipsizeMode.END)
        self.status.set_selectable(True)
        self.pack_start(self.status, False, False, 0)
        session.listeners.append(self._on_session)
        session.commit_hooks.append(self.commit_code)
        self.refresh_all()

    # ------------------------------------------------------------ toolbar
    def _button(self, box, label, fn, tip=None):
        b = Gtk.Button(label=label)
        if tip:
            b.set_tooltip_text(tip)
        b.connect('clicked', lambda *a: fn())
        if isinstance(box, Gtk.FlowBox):
            box.add(b)
        else:
            box.pack_start(b, False, False, 0)
        return b

    def _build_toolbar(self):
        top = Gtk.Box(spacing=4, margin=4)
        self.title = Gtk.Label(xalign=0, ellipsize=Pango.EllipsizeMode.MIDDLE, hexpand=True)
        self.title.set_max_width_chars(60)
        top.pack_start(self.title, True, True, 0)
        self.slot_combo = Gtk.ComboBoxText()
        self.slot_combo.append('2', 'Preset 2 (current)')
        self.slot_combo.append('1', 'Preset 1')
        self.slot_combo.set_tooltip_text('Which preset of the double preset on screen is edited')
        self.slot_combo.connect('changed', self._slot_changed)
        top.pack_start(self.slot_combo, False, False, 0)
        self.dock_btn = Gtk.ToggleButton(label='Dock')
        self.dock_btn.set_tooltip_text('Show the editor at the right of the MilkDrop 3 picture')
        self.dock_btn.connect('toggled', lambda b: self._sync or self.md.dock_editor(b.get_active()))
        top.pack_start(self.dock_btn, False, False, 0)
        self.pack_start(top, False, False, 0)
        # (a flow box: the buttons wrap when the editor is docked in a narrow space)
        bar = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, max_children_per_line=12, min_children_per_line=3,
                          column_spacing=4, row_spacing=4, margin_start=4, margin_end=4, margin_bottom=4)
        self.apply_btn = self._button(bar, 'Apply', self.apply, 'Apply the preset now (Ctrl+Enter)')
        self.apply_btn.get_style_context().add_class('suggested-action')
        self.undo_btn = self._button(bar, 'Undo', self.undo, 'Undo (Ctrl+Z outside the code)')
        self.redo_btn = self._button(bar, 'Redo', self.redo, 'Redo (Ctrl+Y)')
        self._button(bar, 'Revert to file', self.revert, 'Load the saved file again')
        self._button(bar, 'Take from screen', self.take_from_screen,
                     'Edit what the visualizer shows now (with its colours, effects, mash-ups)')
        self._button(bar, 'Open...', self.open_file, 'Open a preset file in the editor and on screen')
        self._button(bar, 'Save', self.save, 'Save (Ctrl+S)')
        self._button(bar, 'Save as...', self.save_as, 'Save as a new preset in your presets folder (Ctrl+Shift+S)')
        self.fmt_combo = Gtk.ComboBoxText()
        self.fmt_combo.set_tooltip_text('File type: chosen from the content (Auto), or yours')
        bar.add(self.fmt_combo)
        self.pack_start(bar, False, False, 0)
        self.banner = Gtk.Label(xalign=0, margin=4, wrap=True)
        self.banner.get_style_context().add_class('wd-md3-banner')
        self.banner.set_no_show_all(True)
        self.pack_start(self.banner, False, False, 0)

    def _slot_changed(self, combo):
        if self._sync or not self.session.doc:
            return
        n = int(combo.get_active_id() or 2)
        s = self.session
        self.commit_code()
        if s.doc.double:
            s.part = n - 1
            s.notify('doc')
            return
        if n == s.slot:
            return
        if s.modified() and not self.confirm('The edited preset has unsaved changes. Edit preset %d instead?' % n):
            self._sync = True
            combo.set_active_id(str(s.slot))
            self._sync = False
            return
        s.load_current(n)

    # ------------------------------------------------------------ Code tab
    def _build_code_tab(self):
        paned = Gtk.Paned(orientation=Gtk.Orientation.HORIZONTAL)
        self.tree_store = Gtk.TreeStore(str, str)      # markup, section id
        for group, ids in CODE_TREE:
            g = self.tree_store.append(None, [GLib.markup_escape_text(group), ''])
            for sid in ids:
                self.tree_store.append(g, [D.SECTIONS[sid][1], sid])
        self.tree_waves = self.tree_store.append(None, ['Custom waves', ''])
        for i in range(D.NUM_WAVES):
            w = self.tree_store.append(self.tree_waves, ['Wave %d' % i, ''])
            for p, lab in D.WAVE_PARTS:
                self.tree_store.append(w, [lab, 'wave%d_%s' % (i, p)])
        self.tree_shapes = self.tree_store.append(None, ['Custom shapes', ''])
        for i in range(D.NUM_SHAPES):
            s = self.tree_store.append(self.tree_shapes, ['Shape %d' % i, ''])
            for p, lab in D.SHAPE_PARTS:
                self.tree_store.append(s, [lab, 'shape%d_%s' % (i, p)])
        self.tree = Gtk.TreeView(model=self.tree_store, headers_visible=False)
        col = Gtk.TreeViewColumn('section', Gtk.CellRendererText(), markup=0)
        self.tree.append_column(col)
        self.tree.get_selection().connect('changed', self._tree_changed)
        sw = Gtk.ScrolledWindow()
        sw.set_size_request(170, -1)
        sw.add(self.tree)
        paned.pack1(sw, False, False)

        right = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        head = Gtk.Box(spacing=6, margin=3)
        self.sec_label = Gtk.Label(xalign=0, hexpand=True)
        head.pack_start(self.sec_label, True, True, 0)
        # buffer settings (bufX_format / mipmap / scale) for buffers A-D
        self.buf_box = Gtk.Box(spacing=4)
        self.buf_fmt = Gtk.ComboBoxText()
        self.buf_fmt.append('16', '16-bit')
        self.buf_fmt.append('32', '32-bit')
        self.buf_mip = Gtk.CheckButton(label='mipmap')
        self.buf_scale = Gtk.SpinButton.new_with_range(0.125, 4.0, 0.125)
        self.buf_scale.set_digits(3)
        for w in (Gtk.Label(label='format'), self.buf_fmt, self.buf_mip, Gtk.Label(label='scale'), self.buf_scale):
            self.buf_box.pack_start(w, False, False, 0)
        self.buf_fmt.connect('changed', self._buf_opt_changed)
        self.buf_mip.connect('toggled', self._buf_opt_changed)
        self.buf_scale.connect('value-changed', self._buf_opt_changed)
        head.pack_start(self.buf_box, False, False, 0)
        ref_btn = Gtk.ToggleButton(label='F9 reference')
        ref_btn.connect('toggled', lambda b: self.ref_rev.set_reveal_child(b.get_active()))
        self.ref_btn = ref_btn
        head.pack_start(ref_btn, False, False, 0)
        right.pack_start(head, False, False, 0)

        mid = Gtk.Box()
        self.stack = Gtk.Stack()
        self.stack.set_hexpand(True)
        self.stack.set_vexpand(True)
        mid.pack_start(self.stack, True, True, 0)
        self.ref_rev = Gtk.Revealer(transition_type=Gtk.RevealerTransitionType.SLIDE_LEFT)
        self.ref_view = Gtk.TextView(editable=False, cursor_visible=False, monospace=True,
                                     wrap_mode=Gtk.WrapMode.WORD_CHAR, left_margin=6, right_margin=6)
        self.ref_view.get_style_context().add_class('wd-md3-ref')
        rsw = Gtk.ScrolledWindow()
        rsw.set_size_request(340, -1)
        rsw.add(self.ref_view)
        self.ref_rev.add(rsw)
        mid.pack_start(self.ref_rev, False, False, 0)
        right.pack_start(mid, True, True, 0)

        self.err_list = Gtk.ListBox()
        self.err_list.set_selection_mode(Gtk.SelectionMode.SINGLE)
        self.err_list.connect('row-activated', self._err_activated)
        esw = Gtk.ScrolledWindow()
        esw.set_size_request(-1, 70)
        esw.set_policy(Gtk.PolicyType.AUTOMATIC, Gtk.PolicyType.AUTOMATIC)
        esw.add(self.err_list)
        right.pack_start(esw, False, False, 0)
        hint = Gtk.Label(xalign=0, margin=2)
        hint.set_markup('<small>Ctrl+Enter apply  \u00b7  Ctrl+Space complete  \u00b7  F9 quick reference  \u00b7  '
                        'Ctrl+S save</small>')
        right.pack_start(hint, False, False, 0)
        paned.pack2(right, True, False)
        self.nb.append_page(paned, Gtk.Label(label='Code'))
        self.completion = {}

    def view_for(self, sid):
        if sid not in self.views:
            lang = D.SECTIONS[sid][4]
            view, buf = make_code_view(lang)
            view.get_style_context().add_class('wd-md3-code')
            sw = Gtk.ScrolledWindow()
            sw.add(view)
            sw.show_all()
            self.stack.add_named(sw, sid)
            self.views[sid] = (view, buf)
            self.completion[sid] = Completion(view)
            if self.session.doc:
                _, _, prefix, bt, _ = D.SECTIONS[sid]
                buffer_set_text(buf, self.session.cur().get_code(prefix, bt))
        return self.views[sid]

    def select_section(self, sid):
        """Shows a code section (and selects it in the list)."""
        self.commit_code()
        self.section = sid
        view, buf = self.view_for(sid)
        self.stack.set_visible_child_name(sid)
        _, label, prefix, bt, lang = D.SECTIONS[sid]
        self.sec_label.set_markup('<b>%s</b>  <small>(%s, keys %s1, %s2, ...)</small>' % (
            GLib.markup_escape_text(label), 'EEL' if lang == 'eel' else 'HLSL / Shadertoy', prefix, prefix))
        self.buf_box.set_visible(sid.startswith('buf'))
        if sid.startswith('buf'):
            self._refresh_buf_opts()
        self.ref_view.get_buffer().set_text(R.quick_reference(sid, lang))
        # select the row without recursion
        self._sync = True
        try:
            def walk(it):
                while it:
                    if self.tree_store[it][1] == sid:
                        path = self.tree_store.get_path(it)
                        self.tree.expand_to_path(path)
                        self.tree.get_selection().select_iter(it)
                        self.tree.scroll_to_cell(path, None, False, 0, 0)
                        return True
                    if walk(self.tree_store.iter_children(it)):
                        return True
                    it = self.tree_store.iter_next(it)
                return False
            walk(self.tree_store.get_iter_first())
        finally:
            self._sync = False
        if self.nb.get_current_page() == 0:
            view.grab_focus()

    def _tree_changed(self, sel):
        if self._sync:
            return
        model, it = sel.get_selected()
        if it is not None and model[it][1]:
            self.select_section(model[it][1])

    def commit_code(self):
        """Code buffers -> document (before apply, save, tab and section changes)."""
        if self._sync or not self.session.doc:
            return
        for sid, (view, buf) in self.views.items():
            t = buffer_text(buf)
            _, _, prefix, bt, _ = D.SECTIONS[sid]
            if t != self.session.cur().get_code(prefix, bt):
                self._sync = True
                try:
                    self.session.set_code(sid, t)
                finally:
                    self._sync = False

    def set_section_text(self, sid, text):
        """As if the user typed it (tests)."""
        view, buf = self.view_for(sid)
        buf.begin_user_action()
        buf.set_text(text)
        buf.end_user_action()

    def section_text(self, sid):
        return buffer_text(self.view_for(sid)[1])

    def _refresh_code(self):
        if not self.session.doc:
            return
        p = self.session.cur()
        for sid, (view, buf) in self.views.items():
            _, _, prefix, bt, _ = D.SECTIONS[sid]
            code = p.get_code(prefix, bt)
            if buffer_text(buf) != code:
                buffer_set_text(buf, code)
        # bold sections that have code
        def walk(it):
            while it:
                sid = self.tree_store[it][1]
                if sid:
                    _, label, prefix, bt, _ = D.SECTIONS[sid]
                    lab = label if not sid.startswith(('wave', 'shape')) else \
                        dict(D.WAVE_PARTS + D.SHAPE_PARTS)[sid.split('_', 1)[1]]
                    has = p.has_code(prefix) and p.get_code(prefix, bt).strip() != ''
                    m = GLib.markup_escape_text(lab)
                    self.tree_store[it][0] = '<b>%s</b>' % m if has else m
                walk(self.tree_store.iter_children(it))
                it = self.tree_store.iter_next(it)
        walk(self.tree_store.get_iter_first())
        for root, kind, n in ((self.tree_waves, 'wave', D.NUM_WAVES), (self.tree_shapes, 'shape', D.NUM_SHAPES)):
            it = self.tree_store.iter_children(root)
            i = 0
            while it:
                on = p.object_enabled(kind, i)
                lab = '%s %d' % (kind.capitalize(), i)
                self.tree_store[it][0] = ('<b>%s</b>  <small>on</small>' % lab) if on else lab
                it = self.tree_store.iter_next(it)
                i += 1

    def _refresh_buf_opts(self):
        sid = self.section
        if not sid.startswith('buf') or not self.session.doc:
            return
        p = self.session.cur()
        L = sid[3]
        self._sync = True
        try:
            self.buf_fmt.set_active_id('32' if p.get_float('buf%s_format' % L, 16) >= 32 else '16')
            self.buf_mip.set_active(p.get_float('buf%s_mipmap' % L, 0) != 0)
            self.buf_scale.set_value(p.get_float('buf%s_scale' % L, 1.0))
        finally:
            self._sync = False

    def _buf_opt_changed(self, *a):
        if self._sync or not self.section.startswith('buf'):
            return
        L = self.section[3]
        fmt = int(self.buf_fmt.get_active_id() or 16)
        mip = 1 if self.buf_mip.get_active() else 0
        sc = round(self.buf_scale.get_value(), 4)

        def fn(p):
            ch = p.set('buf%s_format' % L, fmt)
            ch = (p.set('buf%s_mipmap' % L, 1) if mip else p.remove('buf%s_mipmap' % L)) or ch
            ch = (p.set('buf%s_scale' % L, '%.4f' % sc) if abs(sc - 1.0) > 1e-6 else
                  p.remove('buf%s_scale' % L)) or ch
            return ch
        if self.session.edit(fn, 'bufopt'):
            self.queue_apply()

    def _err_activated(self, lb, row):
        sec, line = row._err[0], row._err[1]
        if sec:
            self.nb.set_current_page(0)
            self.select_section(sec)
            view, buf = self.view_for(sec)
            mark_error(view, buf, line)

    # ------------------------------------------------------------ Parameters tab
    def _build_params_tab(self):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        note = Gtk.Label(xalign=0, margin=6, wrap=True)
        note.set_markup('<small>Changes go live at once. Shift + arrows or wheel: fine steps. Per-frame code can '
                        'override these values (as in MilkDrop).</small>')
        box.pack_start(note, False, False, 0)
        self.param_grids = []
        for title, params in PARAM_GROUPS:
            exp = Gtk.Expander(label=title, expanded=(title == 'Motion'))
            grid = ParamGrid(params, lambda p: param_value(self.session.cur(), p) if self.session.doc else p['default'],
                             self._param_set)
            exp.add(grid)
            box.pack_start(exp, False, False, 0)
            self.param_grids.append(grid)
        sw = Gtk.ScrolledWindow()
        sw.add(box)
        self.nb.append_page(sw, Gtk.Label(label='Parameters'))

    def _param_set(self, p, v):
        if p.get('reload'):
            if p['key'].startswith('PSVERSION'):
                def fn(part):
                    ch = part.set(p['key'], v)
                    if part.get('MILKDROP_PRESET_VERSION') is None or part.get_float('MILKDROP_PRESET_VERSION') < 201:
                        ch = part.set('MILKDROP_PRESET_VERSION', 201) or ch
                    vw = int(part.get_float('PSVERSION_WARP', 0))
                    vc = int(part.get_float('PSVERSION_COMP', 0))
                    ch = part.set('PSVERSION', max(vw, vc)) or ch
                    return ch
                if self.session.edit(fn, 'value:' + p['key']):
                    self.queue_apply()
            return
        self.session.set_value(p['key'], v)

    # ------------------------------------------------------------ Waves / Shapes tab
    def _build_objects_tab(self):
        paned = Gtk.Paned(orientation=Gtk.Orientation.HORIZONTAL)
        left = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.obj_store = Gtk.ListStore(bool, str, str, str, int)   # on, label, summary, kind, index
        self.obj_tree = Gtk.TreeView(model=self.obj_store)
        tog = Gtk.CellRendererToggle()
        tog.connect('toggled', self._obj_toggled)
        self.obj_tree.append_column(Gtk.TreeViewColumn('on', tog, active=0))
        self.obj_tree.append_column(Gtk.TreeViewColumn('', Gtk.CellRendererText(), text=1))
        r = Gtk.CellRendererText()
        r.set_property('foreground', '#999')
        self.obj_tree.append_column(Gtk.TreeViewColumn('', r, text=2))
        for kind, n in (('wave', D.NUM_WAVES), ('shape', D.NUM_SHAPES)):
            for i in range(n):
                self.obj_store.append([False, '%s %d' % (kind.capitalize(), i), '', kind, i])
        self.obj_tree.get_selection().connect('changed', self._obj_selected)
        sw = Gtk.ScrolledWindow()
        sw.set_size_request(220, -1)
        sw.add(self.obj_tree)
        left.pack_start(sw, True, True, 0)
        btns = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, max_children_per_line=3)
        for label, fn, tip in (('Copy', self.obj_copy, 'Copy this wave / shape'),
                               ('Paste', self.obj_paste, 'Paste over this wave / shape'),
                               ('Import...', self.obj_import, 'Load a .wave / .shape file'),
                               ('Export...', self.obj_export, 'Save as a .wave / .shape file'),
                               ('Clear', self.obj_clear, 'Remove this wave / shape from the preset'),
                               ('Edit code', self.obj_code, 'Show its code in the Code tab')):
            b = Gtk.Button(label=label)
            b.set_tooltip_text(tip)
            b.connect('clicked', lambda w, f=fn: f())
            btns.add(b)
        left.pack_start(btns, False, False, 0)
        paned.pack1(left, False, False)
        self.obj_props = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.wave_grid = ParamGrid(WAVE_PROPS, lambda p: self._obj_get(p), lambda p, v: self._obj_set(p, v))
        self.shape_grid = ParamGrid(SHAPE_PROPS, lambda p: self._obj_get(p), lambda p, v: self._obj_set(p, v))
        self.obj_title = Gtk.Label(xalign=0, margin=6)
        self.obj_props.pack_start(self.obj_title, False, False, 0)
        self.obj_props.pack_start(self.wave_grid, False, False, 0)
        self.obj_props.pack_start(self.shape_grid, False, False, 0)
        psw = Gtk.ScrolledWindow()
        psw.add(self.obj_props)
        paned.pack2(psw, True, False)
        self.nb.append_page(paned, Gtk.Label(label='Waves / Shapes'))
        self.obj_sel = ('wave', 0)
        self._clip = None

    def _obj_key(self, p):
        kind, i = self.obj_sel
        return '%scode_%d_%s' % (kind, i, p['key'])

    def _obj_get(self, p):
        if not self.session.doc:
            return p['default']
        return param_value(self.session.cur(), p, self._obj_key(p))

    def _obj_set(self, p, v):
        key = self._obj_key(p)
        if p['key'] == 'enabled':
            if self.session.edit(lambda part: part.set(key, int(v)), 'enable'):
                self.queue_apply(0)
            return
        self.session.set_value(key, v)
        self._refresh_objects(lists_only=True)

    def _obj_toggled(self, cell, path):
        row = self.obj_store[path]
        key = '%scode_%d_enabled' % (row[3], row[4])
        on = not row[0]
        if self.session.edit(lambda part: part.set(key, 1 if on else 0), 'enable'):
            self.queue_apply(0)

    def _obj_selected(self, sel):
        model, it = sel.get_selected()
        if it is None:
            return
        self.obj_sel = (model[it][3], model[it][4])
        self._refresh_objects()

    def select_object(self, kind, i):
        n = (0 if kind == 'wave' else D.NUM_WAVES) + i
        self.obj_tree.get_selection().select_path(Gtk.TreePath.new_from_indices([n]))
        self.obj_sel = (kind, i)
        self._refresh_objects()

    def _refresh_objects(self, lists_only=False):
        if not self.session.doc:
            return
        p = self.session.cur()
        for row in self.obj_store:
            kind, i = row[3], row[4]
            row[0] = p.object_enabled(kind, i)
            if kind == 'wave':
                n = int(p.get_float('wavecode_%d_samples' % i, 512))
                code = sum(1 for s in ('init', 'per_frame', 'per_point') if p.has_code('wave_%d_%s' % (i, s)))
                row[2] = '%d samples%s' % (n, ', %d code parts' % code if code else '')
            else:
                n = int(p.get_float('shapecode_%d_sides' % i, 4))
                code = sum(1 for s in ('init', 'per_frame') if p.has_code('shape_%d_%s' % (i, s)))
                row[2] = '%d sides%s' % (n, ', %d code parts' % code if code else '')
        if lists_only:
            return
        kind, i = self.obj_sel
        self.obj_title.set_markup('<b>%s %d</b>' % (kind.capitalize(), i))
        self.wave_grid.set_visible(kind == 'wave')
        self.shape_grid.set_visible(kind == 'shape')
        (self.wave_grid if kind == 'wave' else self.shape_grid).refresh()

    def obj_copy(self):
        kind, i = self.obj_sel
        txt = self.session.cur().export_object(kind, i)
        self._clip = (kind, txt)
        try:
            Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text(txt, -1)
        except Exception:
            pass
        self.say('%s %d copied' % (kind.capitalize(), i))

    def obj_paste(self):
        kind, i = self.obj_sel
        txt = None
        if self._clip and self._clip[0] == kind:
            txt = self._clip[1]
        if txt is None:
            try:
                txt = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).wait_for_text()
            except Exception:
                txt = None
        if not txt or not self.session.edit(lambda p: p.import_object(kind, i, txt), 'paste'):
            self.say('Nothing to paste: copy a %s first' % kind)
            return
        self.queue_apply(0)
        self.say('Pasted into %s %d' % (kind, i))

    def obj_import(self):
        kind, i = self.obj_sel
        dlg = Gtk.FileChooserDialog(title='Import a .%s file' % kind, transient_for=self.get_toplevel(),
                                    action=Gtk.FileChooserAction.OPEN)
        dlg.add_buttons('Cancel', Gtk.ResponseType.CANCEL, 'Import', Gtk.ResponseType.OK)
        flt = Gtk.FileFilter()
        flt.set_name('MilkDrop %ss' % kind)
        flt.add_pattern('*.%s' % kind)
        dlg.add_filter(flt)
        mine = UI.user_dir(kind + 's')
        dlg.set_current_folder(mine)
        for d in self.md.object_dirs(kind):
            try:
                dlg.add_shortcut_folder(d)
            except GLib.Error:
                pass
        path = dlg.get_filename() if dlg.run() == Gtk.ResponseType.OK else None
        dlg.destroy()
        if path:
            self.import_object_file(kind, i, path)

    def import_object_file(self, kind, i, path):
        try:
            txt = read_text(path)
        except OSError as ex:
            self.say('Could not read %s: %s' % (path, ex))
            return False
        if self.session.edit(lambda p: p.import_object(kind, i, txt), 'import'):
            self.queue_apply(0)
            self.say('%s %d: imported %s' % (kind.capitalize(), i, os.path.basename(path)))
            return True
        self.say('%s has no %s keys' % (os.path.basename(path), kind))
        return False

    def obj_export(self):
        kind, i = self.obj_sel
        dlg = Gtk.FileChooserDialog(title='Export as a .%s file' % kind, transient_for=self.get_toplevel(),
                                    action=Gtk.FileChooserAction.SAVE)
        dlg.add_buttons('Cancel', Gtk.ResponseType.CANCEL, 'Export', Gtk.ResponseType.OK)
        dlg.set_do_overwrite_confirmation(True)
        dlg.set_current_folder(UI.user_dir(kind + 's'))
        dlg.set_current_name('%s %s %d.%s' % (self.session.name(), kind, i, kind))
        path = dlg.get_filename() if dlg.run() == Gtk.ResponseType.OK else None
        dlg.destroy()
        if path:
            self.export_object_file(kind, i, path)

    def export_object_file(self, kind, i, path):
        if not path.endswith('.' + kind):
            path += '.' + kind
        write_text(path, self.session.cur().export_object(kind, i), self.session.enc())
        self.say('Saved %s' % path)
        return path

    def obj_clear(self):
        kind, i = self.obj_sel

        def fn(p):
            keys = [k for _, k, _ in p._object_keys(kind, i)]
            for k in keys:
                p.remove(k)
            return bool(keys)
        if self.session.edit(fn, 'clear'):
            self.queue_apply(0)

    def obj_code(self):
        kind, i = self.obj_sel
        self.nb.set_current_page(0)
        self.select_section('%s%d_per_frame' % (kind, i))

    # ------------------------------------------------------------ Effects tab
    def _build_effects_tab(self):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6, margin=8)
        box.pack_start(Gtk.Label(label='Colour (lines in the comp shader, as MilkDrop 3 saves them)', xalign=0),
                       False, False, 0)
        self.fx_params = [F('r', 'Red', 0.0, 2.0, 0.01, 1.0), F('g', 'Green', 0.0, 2.0, 0.01, 1.0),
                          F('b', 'Blue', 0.0, 2.0, 0.01, 1.0), F('bright', 'Brightness', 0.1, 4.0, 0.01, 1.0),
                          F('sharp', 'Sharpness', -0.8, 2.4, 0.05, 0.0)]
        self.fx_vals = {p['key']: p['default'] for p in self.fx_params}
        self.fx_grid = ParamGrid(self.fx_params, lambda p: self.fx_vals[p['key']], self._fx_set)
        box.pack_start(self.fx_grid, False, False, 0)
        box.pack_start(Gtk.Label(label='Effects', xalign=0), False, False, 0)
        flow = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, max_children_per_line=6)
        self.fx_buttons = {}
        self.fx_defs = []
        lib = self.md.lib
        for line in _s(lib.md3_effect_list() if lib else b'').splitlines():
            parts = line.split('\t', 2)
            if len(parts) == 3:
                self.fx_defs.append((parts[0], parts[1] == '1', parts[2]))
        for name, top, body in self.fx_defs:
            b = Gtk.ToggleButton(label=name)
            b.connect('toggled', self._fx_toggled, name, top, body)
            flow.add(b)
            self.fx_buttons[name] = b
        box.pack_start(flow, False, False, 0)
        box.pack_start(Gtk.Label(label='Speed of this preset (saved with it: GlobalSpeed)', xalign=0), False, False, 0)
        self.speed_grid = ParamGrid([F('GlobalSpeed', 'Speed', 0.05, 5.0, 0.01, 1.0)],
                                    lambda p: self.session.cur().get_float('GlobalSpeed', 1.0) if self.session.doc
                                    else 1.0, self._speed_set)
        box.pack_start(self.speed_grid, False, False, 0)
        sw = Gtk.ScrolledWindow()
        sw.add(box)
        self.nb.append_page(sw, Gtk.Label(label='Effects'))

    def _speed_set(self, p, v):
        if abs(v - 1.0) < 1e-6:
            if self.session.edit(lambda part: part.remove('GlobalSpeed'), 'value:GlobalSpeed'):
                self.md.lib.md3_set_preset_values(self.md.eng, b'GlobalSpeed=1', self.session.target_slot())
        else:
            self.session.set_value('GlobalSpeed', '%.3f' % v)

    def comp_code(self, part):
        """The comp shader of the edited preset; a preset without one gets the shader the engine
        made for it (and the MilkDrop 2 header), so effects can be added."""
        code = part.get_code('comp_', True)
        if code.strip():
            return code
        try:
            lib, e = self.md.lib, self.md.eng
            shown = self.session.double_shown()
            slot = self.session.target_slot()
            if shown and slot == 1:
                ep = new_doc(decode(lib.md3_export_preset(e, 1) or b'')).part(0)
            else:
                d = new_doc(decode(lib.md3_export_preset(e, 2) or b''))
                ep = d.part(1 if d.double else 0)
            code = ep.get_code('comp_', True)
        except Exception:
            code = ''
        if code and part.get_float('MILKDROP_PRESET_VERSION', 100) < 201:
            part.set('MILKDROP_PRESET_VERSION', 201)
            part.set('PSVERSION', 2)
            if part.get('PSVERSION_WARP') is None:
                part.set('PSVERSION_WARP', 2)
            part.set('PSVERSION_COMP', 2)
        return code

    def _fx_toggled(self, btn, name, top, body):
        if self._sync:
            return
        on = btn.get_active()

        def fn(p):
            code = self.comp_code(p)
            new = D.set_effect(code, name, body if on else None, top)
            if new is None:
                return False
            return p.set_code('comp_', new, True)
        if self.session.edit(fn, 'fx:' + name):
            self.queue_apply(0)
        else:
            self._sync = True
            btn.set_active(not on)
            self._sync = False
            self.say('This comp shader has no shader_body / mainImage to put %s into' % name)

    def _fx_set(self, p, v):
        self.fx_vals[p['key']] = v
        if self._fx_id:
            GLib.source_remove(self._fx_id)
        self._fx_id = GLib.timeout_add(250, self._fx_commit)

    def _fx_commit(self):
        self._fx_id = 0
        r, g, b = self.fx_vals['r'], self.fx_vals['g'], self.fx_vals['b']
        br, sh = self.fx_vals['bright'], self.fx_vals['sharp']

        def fn(p):
            code = self.comp_code(p)
            neutral = abs(r - 1) < 1e-3 and abs(g - 1) < 1e-3 and abs(b - 1) < 1e-3
            code = D.set_effect(code, 'Color', None if neutral else 'ret *= float3(%.3f,%.3f,%.3f);' % (r, g, b))
            if code is None:
                return False
            code = D.set_effect(code, 'Brightness', None if abs(br - 1) < 0.02 else 'ret *= %.3f;' % br)
            if abs(sh) < 0.05:
                code = D.set_effect(code, 'Sharpness', None)
            elif sh > 0:
                code = D.set_effect(code, 'Sharpness', 'ret += (ret - GetBlur1(uv))*%.2f;' % sh)
            else:
                code = D.set_effect(code, 'Sharpness', 'ret = lerp(ret, GetBlur1(uv), %.2f);' % -sh)
            return code is not None and p.set_code('comp_', code, True)
        if self.session.edit(fn, 'fx:colour'):
            self.queue_apply(0)
        return False

    def _refresh_effects(self):
        if not self.session.doc:
            return
        code = self.session.cur().get_code('comp_', True)
        self._sync = True
        try:
            for name, b in self.fx_buttons.items():
                b.set_active(D.has_effect(code, name))
        finally:
            self._sync = False
        line = D.effect_line(code, 'Color')
        m = re.search(r'float3\(\s*([-\d.]+)\s*,\s*([-\d.]+)\s*,\s*([-\d.]+)', line)
        self.fx_vals.update(r=float(m.group(1)), g=float(m.group(2)), b=float(m.group(3))) if m else \
            self.fx_vals.update(r=1.0, g=1.0, b=1.0)
        m = re.search(r'ret \*= ([-\d.]+)', D.effect_line(code, 'Brightness'))
        self.fx_vals['bright'] = float(m.group(1)) if m else 1.0
        sl = D.effect_line(code, 'Sharpness')
        m1 = re.search(r'GetBlur1\(uv\)\)\*([-\d.]+)', sl)
        m2 = re.search(r'lerp\(ret, GetBlur1\(uv\), ([-\d.]+)', sl)
        self.fx_vals['sharp'] = float(m1.group(1)) if m1 else (-float(m2.group(1)) if m2 else 0.0)
        self.fx_grid.refresh()
        self.speed_grid.refresh()

    # ------------------------------------------------------------ Mash-up tab
    def _build_mash_tab(self):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6, margin=8)
        box.pack_start(Gtk.Label(label='Take each part from a preset you choose (empty = keep the current part).',
                                 xalign=0, wrap=True), False, False, 0)
        grid = Gtk.Grid(column_spacing=6, row_spacing=4)
        self.mash_paths = [None] * 5
        self.mash_entries = []
        for i, name in enumerate(UI.MASH_PARTS):
            grid.attach(Gtk.Label(label='%d  %s' % (i + 1, name), xalign=0), 0, i, 1, 1)
            ent = Gtk.Entry(editable=False, hexpand=True, placeholder_text='(current preset)')
            grid.attach(ent, 1, i, 1, 1)
            self.mash_entries.append(ent)
            for j, (label, fn) in enumerate((('Choose...', self._mash_choose), ('Random', self._mash_random),
                                             ('Clear', self._mash_clear))):
                b = Gtk.Button(label=label)
                b.connect('clicked', lambda w, i=i, f=fn: f(i))
                grid.attach(b, 2 + j, i, 1, 1)
        box.pack_start(grid, False, False, 0)
        row = Gtk.Box(spacing=6)
        b = Gtk.Button(label='Apply the mash-up')
        b.get_style_context().add_class('suggested-action')
        b.connect('clicked', lambda *a: self.mash_apply())
        row.pack_start(b, False, False, 0)
        b = Gtk.Button(label='All random')
        b.connect('clicked', lambda *a: [self._mash_random(i) for i in range(5)])
        row.pack_start(b, False, False, 0)
        box.pack_start(row, False, False, 0)
        self.nb.append_page(box, Gtk.Label(label='Mash-up'))

    def set_mash_part(self, i, path):
        self.mash_paths[i] = path
        self.mash_entries[i].set_text(os.path.basename(path) if path else '')
        self.mash_entries[i].set_tooltip_text(path or '')

    def _mash_choose(self, i):
        p = self.md.pick_preset('Mash-up part %d: %s' % (i + 1, UI.MASH_PARTS[i]))
        if p:
            self.set_mash_part(i, p)

    def _mash_random(self, i):
        import random
        if self.md.presets:
            self.set_mash_part(i, random.choice(self.md.presets))

    def _mash_clear(self, i):
        self.set_mash_part(i, None)

    def mash_apply(self):
        import ctypes
        if not any(self.mash_paths):
            self.say('Choose a preset for at least one part')
            return False
        if self.session.modified() and not self.confirm('The edited preset has changes that are not saved. '
                                                        'Replace it with the mash-up?'):
            return False
        arr = (ctypes.c_char_p * 5)(*[_b(p) if p else None for p in self.mash_paths])
        lib, e = self.md.lib, self.md.eng
        s0 = lib.md3_get_preset_serial(e)
        if not lib.md3_load_mashup(e, arr):
            self.say('The mash-up could not be made')
            return False
        t0 = time.monotonic()

        def wait():
            if (lib.md3_get_preset_serial(e) == s0 or lib.md3_load_pending(e)) and time.monotonic() - t0 < 20:
                return True
            self.session.own_serials.add(lib.md3_get_preset_serial(e))
            self.session.load_current(self.session.slot, source='screen')
            self.say('Mash-up applied: Save as... keeps it')
            return False
        GLib.timeout_add(80, wait)
        return True

    # ------------------------------------------------------------ Sprites tab
    def _build_sprites_tab(self):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6, margin=8)
        box.pack_start(Gtk.Label(label='Up to three sprites saved in the preset ([SPRITE1_BEGIN] ... sections).',
                                 xalign=0, wrap=True), False, False, 0)
        self.sp_widgets = {}
        self.sp_params = [F('SpriteAlpha', 'Opacity', 0, 1, 0.01, 1.0), F('SpriteX', 'x', -1, 1, 0.01, 0.0),
                          F('SpriteY', 'y', -1, 1, 0.01, 0.0), F('SpriteSX', 'Size x', -4, 4, 0.01, 1.0),
                          F('SpriteSY', 'Size y', -4, 4, 0.01, 1.0), F('SpriteRot', 'Rotation', 0, 2, 1, 0, 0),
                          F('SpriteSpeed', 'Rotation speed', 0, 4, 0.01, 0.0),
                          F('SpriteRepeatX', 'Repeat x', 1, 8, 1, 1, 0), F('SpriteRepeatY', 'Repeat y', 1, 8, 1, 1, 0),
                          E('SpriteLayer', 'Layer', [(i, 'Layer %d' % (i + 1)) for i in range(5)]),
                          E('SpriteBlend', 'Blend', [(i, '%d %s' % (i, n)) for i, n in enumerate(UI.BLEND_NAMES)]),
                          B('SpriteBurn', 'Burn')]
        for n in (1, 2, 3):
            fr = Gtk.Frame(label='Sprite %d' % n)
            vb = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2, margin=4)
            row = Gtk.Box(spacing=6)
            on = Gtk.CheckButton(label='In this preset')
            on.connect('toggled', lambda w, n=n: self._sp_on(n, w.get_active()))
            row.pack_start(on, False, False, 0)
            ent = Gtk.Entry(hexpand=True, placeholder_text='picture (sprites\\name.png or a full path)')
            ent.connect('changed', lambda w, n=n: self._sp_field(n, 'SpriteName', w.get_text()))
            row.pack_start(ent, True, True, 0)
            pick = Gtk.Button(label='Picture...')
            pick.connect('clicked', lambda w, n=n, e=ent: self._sp_pick(n, e))
            row.pack_start(pick, False, False, 0)
            vb.pack_start(row, False, False, 0)
            grid = ParamGrid(self.sp_params, lambda p, n=n: self._sp_get(n, p), lambda p, v, n=n: self._sp_set(n, p, v))
            vb.pack_start(grid, False, False, 0)
            code = Gtk.TextView(monospace=True)
            code.get_buffer().connect('changed', lambda b, n=n: self._sp_field(n, 'code', buffer_text(b)))
            csw = Gtk.ScrolledWindow()
            csw.set_size_request(-1, 60)
            csw.add(code)
            vb.pack_start(Gtk.Label(label='code (runs every frame: sx, sy, x, y, rot, a ...)', xalign=0), False, False, 0)
            vb.pack_start(csw, False, False, 0)
            fr.add(vb)
            box.pack_start(fr, False, False, 0)
            self.sp_widgets[n] = (on, ent, grid, code)
        sw = Gtk.ScrolledWindow()
        sw.add(box)
        self.nb.append_page(sw, Gtk.Label(label='Sprites'))

    def _sp_get(self, n, p):
        d = self.session.cur().get_sprite(n) if self.session.doc else None
        if not d or p['key'] not in d:
            return p['default']
        try:
            return float(d[p['key']]) if p['kind'] == 'f' else int(float(d[p['key']]))
        except ValueError:
            return p['default']

    def _sp_change(self, n, fn):
        if self._sync or not self.session.doc:
            return

        def edit(part):
            d = part.get_sprite(n)
            if d is None:
                return False
            fn(d)
            return part.set_sprite(n, d)
        if self.session.edit(edit, 'sprite%d' % n):
            self.queue_apply(500)

    def _sp_set(self, n, p, v):
        val = ('%.6f' % v) if p['kind'] == 'f' else str(int(v))
        self._sp_change(n, lambda d: d.__setitem__(p['key'], val))

    def _sp_field(self, n, key, val):
        def fn(d):
            if key == 'code':
                for k in [k for k in d if re.match(r'code_\d+\Z', k)]:
                    del d[k]
                d['code'] = val
            else:
                d[key] = val
        self._sp_change(n, fn)

    def _sp_on(self, n, on):
        if self._sync:
            return

        def fn(part):
            if on:
                if part.get_sprite(n) is not None:
                    return False
                return part.set_sprite(n, {'SpriteName': '', 'SpriteLayer': '4', 'SpriteBlend': '0',
                                           'SpriteAlpha': '1.000000', 'SpriteBurn': '0', 'SpriteX': '0.000000',
                                           'SpriteY': '0.000000', 'SpriteSX': '0.500000', 'SpriteSY': '0.500000'})
            return part.set_sprite(n, None)
        if self.session.edit(fn, 'sprite-on'):
            self.queue_apply(0)
            self._refresh_sprites()

    def _sp_pick(self, n, ent):
        dlg = Gtk.FileChooserDialog(title='Sprite picture', transient_for=self.get_toplevel(),
                                    action=Gtk.FileChooserAction.OPEN)
        dlg.add_buttons('Cancel', Gtk.ResponseType.CANCEL, 'Choose', Gtk.ResponseType.OK)
        flt = Gtk.FileFilter()
        flt.set_name('Pictures')
        for p in ('*.png', '*.jpg', '*.jpeg', '*.bmp', '*.gif', '*.tga', '*.dds'):
            flt.add_pattern(p)
            flt.add_pattern(p.upper())
        dlg.add_filter(flt)
        path = dlg.get_filename() if dlg.run() == Gtk.ResponseType.OK else None
        dlg.destroy()
        if path:
            if self.session.cur().get_sprite(n) is None:
                self.sp_widgets[n][0].set_active(True)
            ent.set_text(path)

    def _refresh_sprites(self):
        if not self.session.doc:
            return
        self._sync = True
        try:
            p = self.session.cur()
            for n, (on, ent, grid, code) in self.sp_widgets.items():
                d = p.get_sprite(n)
                on.set_active(d is not None)
                for w in (ent, grid, code):
                    w.set_sensitive(d is not None)
                ent.set_text((d or {}).get('SpriteName', ''))
                txt = p.sprite_code(d, 'code') if d else ''
                if buffer_text(code.get_buffer()) != txt:
                    code.get_buffer().set_text(txt)
                grid.refresh()
        finally:
            self._sync = False

    # ------------------------------------------------------------ session events
    def refresh_all(self):
        s = self.session
        self._sync = True
        try:
            shown = s.double_shown() or (s.doc is not None and s.doc.double)
            self.slot_combo.set_visible(shown)
            self.slot_combo.set_no_show_all(not shown)
            self.slot_combo.set_active_id(str((s.part + 1) if (s.doc and s.doc.double) else s.slot))
            self.fmt_combo.remove_all()
            for fid, label in s.formats():
                self.fmt_combo.append(fid, label)
            self.fmt_combo.set_active_id('auto')
            self.dock_btn.set_active(bool(self.md.editor_docked))
        finally:
            self._sync = False
        self._refresh_code()
        for g in self.param_grids:
            g.refresh()
        self._refresh_objects()
        self._refresh_effects()
        self._refresh_sprites()
        self._refresh_title()
        if self.section:
            self.select_section(self.section)

    def _refresh_title(self):
        s = self.session
        if not s.doc:
            self.title.set_text('No preset')
            return
        mod = ' *' if s.modified() else ''
        where = label_safe(s.doc.path) or 'not saved yet'
        home = os.path.expanduser('~')
        if s.doc.path and home and where.startswith(home + os.sep):
            where = '~' + where[len(home):]
        kind = s.doc.auto_ext()
        extra = ''
        if s.doc.double:
            extra = '  -  editing preset %d of the double preset' % (s.part + 1)
        elif s.double_shown():
            extra = '  -  preset %d on screen' % s.slot
        self.title.set_markup('<b>%s%s</b>  <small>%s  (%s)%s</small>' % (
            GLib.markup_escape_text(s.name()), mod, GLib.markup_escape_text(where), kind,
            GLib.markup_escape_text(extra)))
        self.undo_btn.set_sensitive(bool(s.undo_stack))
        self.redo_btn.set_sensitive(bool(s.redo_stack))

    def _on_session(self, what, *args):
        if what == 'doc':
            if not self._sync:
                self.refresh_all()
        elif what in ('values', 'code'):
            self._refresh_title()
            if what == 'code':
                self._refresh_code()
        elif what == 'applying':
            self.say('Applying...')
            self._clear_errors()
        elif what == 'applied':
            self.show_errors(args[0])
            self._refresh_title()
        elif what == 'saved':
            self._refresh_title()
            self.say('Saved %s' % args[0])
        elif what == 'foreign':
            self.banner.set_text('The visualizer moved to another preset. Your edited preset is still here: '
                                 'Apply puts it back on screen (lock the preset with ` to stay on it).')
            self.banner.show()
            return
        if what in ('doc', 'applied'):
            self.banner.hide()

    def _clear_errors(self):
        for r in self.err_list.get_children():
            self.err_list.remove(r)
        for sid, (view, buf) in self.views.items():
            mark_error(view, buf, 0, False)

    def show_errors(self, errors):
        self._clear_errors()
        if not errors:
            st = self.md.lib.md3_get_shader_status(self.md.eng) if self.md.eng else 0
            self.say('Applied - no errors' if not (st & 10) else 'Applied')
            return
        first = None
        for sec, line, msg, full in errors:
            lab = Gtk.Label(xalign=0, ellipsize=Pango.EllipsizeMode.END)
            where = D.SECTIONS[sec][1] if sec else 'preset'
            lab.set_markup('<span foreground="#ff8080">\u25cf</span> <b>%s%s</b>: %s' % (
                GLib.markup_escape_text(where), (', line %d' % line) if line else '', GLib.markup_escape_text(msg)))
            lab.set_tooltip_text(full)
            row = Gtk.ListBoxRow()
            row._err = (sec, line, msg)
            row.add(lab)
            self.err_list.add(row)
            if sec and line:
                view, buf = self.view_for(sec)
                mark_error(view, buf, line)
                if first is None:
                    first = (sec, line)
        self.err_list.show_all()
        if first:
            self.nb.set_current_page(0)
            self.select_section(first[0])
            view, buf = self.view_for(first[0])
            mark_error(view, buf, first[1])
        self.say('%d error%s - %s' % (len(errors), '' if len(errors) == 1 else 's', errors[0][2]))

    def say(self, text):
        self.status.set_text(text)

    def confirm(self, text, ok='Yes'):
        d = Gtk.MessageDialog(transient_for=self.get_toplevel(), modal=True, message_type=Gtk.MessageType.QUESTION,
                              buttons=Gtk.ButtonsType.NONE, text=text)
        d.add_buttons('Cancel', Gtk.ResponseType.CANCEL, ok, Gtk.ResponseType.OK)
        r = d.run()
        d.destroy()
        return r == Gtk.ResponseType.OK

    # ------------------------------------------------------------ actions
    def queue_apply(self, ms=300):
        if self._sp_id:
            GLib.source_remove(self._sp_id)
        self._sp_id = GLib.timeout_add(max(1, ms), self._apply_later)

    def _apply_later(self):
        self._sp_id = 0
        self.session.apply()
        return False

    def apply(self):
        self.commit_code()
        return self.session.apply()

    def undo(self):
        if not self.session.undo():
            self.say('Nothing to undo')

    def redo(self):
        if not self.session.redo():
            self.say('Nothing to redo')

    def revert(self):
        s = self.session
        if not s.doc or not s.doc.path:
            self.say('This preset has no file yet')
            return
        if s.modified() and not self.confirm('Throw away the changes and load %s again?' %
                                             os.path.basename(s.doc.path), 'Revert'):
            return
        s.revert()
        self.say('Reverted to %s' % s.doc.path)

    def take_from_screen(self):
        if self.session.modified() and not self.confirm('Replace the edited preset with what is on screen now?'):
            return
        self.session.load_current(self.session.slot, source='screen')

    def open_file(self):
        dlg = Gtk.FileChooserDialog(title='Open a preset', transient_for=self.get_toplevel(),
                                    action=Gtk.FileChooserAction.OPEN)
        dlg.add_buttons('Cancel', Gtk.ResponseType.CANCEL, 'Open', Gtk.ResponseType.OK)
        flt = Gtk.FileFilter()
        flt.set_name('MilkDrop presets')
        for p in ('*.milk', '*.milk2', '*.milk3', '*.mil'):
            flt.add_pattern(p)
        dlg.add_filter(flt)
        dlg.set_current_folder(UI.user_dir('presets'))
        path = dlg.get_filename() if dlg.run() == Gtk.ResponseType.OK else None
        dlg.destroy()
        if path:
            self.open_path(path)

    def open_path(self, path):
        if self.session.modified() and not self.confirm('The edited preset has unsaved changes. Open %s anyway?' %
                                                        os.path.basename(path)):
            return False
        self.session.load_file(path)
        self.session.apply()
        return True

    def _fmt(self):
        return self.fmt_combo.get_active_id() or 'auto'

    def save(self):
        s = self.session
        if not s.doc:
            return None
        fmt = self._fmt()
        path = s.doc.path
        if not path or fmt in ('part1', 'part2'):
            return self.save_as()
        _, ext = s.save_text(fmt)
        if os.path.splitext(path)[1].lower() not in (ext, '.mil'):
            # the content changed type (a .milk that now has buffers is a .milk3): Save as
            self.say('This preset is now a %s file: choose its name' % ext)
            return self.save_as(os.path.splitext(os.path.basename(path))[0] + ext)
        real = os.path.realpath(path)
        if real in s.written:
            return s.write(path, fmt)
        if in_user_dir(path):
            if not self.confirm('Overwrite %s?' % os.path.basename(path), 'Overwrite'):
                return None
            return s.write(path, fmt)
        d = Gtk.MessageDialog(transient_for=self.get_toplevel(), modal=True, message_type=Gtk.MessageType.WARNING,
                              buttons=Gtk.ButtonsType.NONE,
                              text='%s is not in your Wavedeck presets folder' % os.path.basename(path))
        d.format_secondary_text('It belongs to a preset collection:\n%s\n\nSave a copy in your presets folder, or '
                                'change the original file?' % path)
        d.add_buttons('Cancel', Gtk.ResponseType.CANCEL, 'Overwrite the original', 2, 'Save a copy', 1)
        d.set_default_response(1)
        r = d.run()
        d.destroy()
        if r == 1:
            stem = os.path.splitext(os.path.basename(path))[0]
            return s.write(UI.unique_path(UI.user_dir('presets'), stem, ext), fmt)
        if r == 2:
            return s.write(path, fmt)
        return None

    def save_as(self, name=None):
        s = self.session
        if not s.doc:
            return None
        fmt = self._fmt()
        _, ext = s.save_text(fmt)
        dlg = Gtk.FileChooserDialog(title='Save the preset as', transient_for=self.get_toplevel(),
                                    action=Gtk.FileChooserAction.SAVE)
        dlg.add_buttons('Cancel', Gtk.ResponseType.CANCEL, 'Save', Gtk.ResponseType.OK)
        dlg.set_do_overwrite_confirmation(True)
        dlg.set_current_folder(UI.user_dir('presets'))
        dlg.set_current_name(name or (s.name() + ext))
        path = dlg.get_filename() if dlg.run() == Gtk.ResponseType.OK else None
        dlg.destroy()
        if not path:
            return None
        if not os.path.splitext(path)[1]:
            path += ext
        out = s.write(path, fmt)
        self.md.preset_saved(out)
        return out

    def handle_key(self, ev):
        """Keys of the editor (called by the window holding it). True if used."""
        k = ev.keyval
        ctrl = bool(ev.state & Gdk.ModifierType.CONTROL_MASK)
        shift = bool(ev.state & Gdk.ModifierType.SHIFT_MASK)
        comp = self.completion.get(self.section)
        focus = self.get_toplevel().get_focus() if self.get_toplevel() else None
        in_code = focus is not None and self.section in self.views and focus is self.views[self.section][0]
        if comp and comp.visible() and comp.key(k):
            return True
        if ctrl and k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            self.apply()
            return True
        if ctrl and k == Gdk.KEY_space:
            if in_code:
                self.completion[self.section].show(self.section, D.SECTIONS[self.section][4])
            return True
        if k == Gdk.KEY_F9:
            self.nb.set_current_page(0)
            self.ref_btn.set_active(not self.ref_btn.get_active())
            return True
        lk = Gdk.keyval_to_lower(k)
        if ctrl and lk == Gdk.KEY_s:
            (self.save_as if shift else self.save)()
            return True
        if ctrl and lk in (Gdk.KEY_z, Gdk.KEY_y) and not isinstance(focus, (Gtk.TextView, Gtk.Entry)):
            (self.redo if (lk == Gdk.KEY_y or shift) else self.undo)()
            return True
        if ctrl and lk == Gdk.KEY_e:
            self.md.toggle_editor()
            return True
        return False


class EditorWindow(Gtk.Window):
    """The editor in its own window (undocked)."""

    def __init__(self, md):
        super().__init__(title='MilkDrop 3 preset editor - Wavedeck')
        self.md = md
        w, h = md.cfg.get('milkdrop3_editor_size') or (900, 680)
        self.set_default_size(int(w), int(h))
        self.set_transient_for(None)
        self.connect('key-press-event', self._key)
        self.connect('delete-event', self._delete)
        self.connect('configure-event', self._configure)

    def _key(self, w, ev):
        p = self.md.editor_panel
        return bool(p and p.handle_key(ev))

    def _delete(self, w, ev):
        self.md.close_editor()
        return True

    def _configure(self, w, ev):
        self.md.cfg['milkdrop3_editor_size'] = list(self.get_size())
        return False


EDITOR_CSS = b'''
.wd-md3-code, .wd-md3-code text { font-family: monospace; font-size: 11pt; }
.wd-md3-code-plain text { background-color: #1e1f22; color: #d8d8d8; }
.wd-md3-ref text { font-size: 9pt; }
.wd-md3-banner { background-color: #6a4b10; color: #ffffff; }
'''
