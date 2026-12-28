"""MilkDrop preset documents for the MilkDrop 3 preset editor (phase 5).

A PresetDoc is the text of a .milk / .milk3 (one preset) or .milk2 (two presets) file.  It is
edited in place: every line keeps its own text and line ending, so a preset that is opened and
saved without changes is written back byte for byte, and an edit only touches the lines of the
keys it changes.  Code sections (per_frame_1=..., warp_1=`...) are read and written as one text,
the way MilkDrop and MilkPanel show them.

No GTK here: the module is used by the editor, the m menu and the tests.
"""
import re

LINE_RE = re.compile(r'(\r\n|\n|\r)')
KEY_RE = re.compile(r'([A-Za-z_][A-Za-z0-9_]*)=(.*)\Z', re.S)

# ---------------------------------------------------------------- code sections
# (id, label, key prefix, shader text with a leading backtick, language)
MAIN_SECTIONS = [
    ('init', 'Init (per-frame init)', 'per_frame_init_', False, 'eel'),
    ('per_frame', 'Per-frame', 'per_frame_', False, 'eel'),
    ('per_vertex', 'Per-vertex', 'per_pixel_', False, 'eel'),
    ('common', 'Common', 'common_', True, 'hlsl'),
    ('bufA', 'Buffer A', 'bufA_', True, 'hlsl'),
    ('bufB', 'Buffer B', 'bufB_', True, 'hlsl'),
    ('bufC', 'Buffer C', 'bufC_', True, 'hlsl'),
    ('bufD', 'Buffer D', 'bufD_', True, 'hlsl'),
    ('warp', 'Warp shader', 'warp_', True, 'hlsl'),
    ('comp', 'Comp shader', 'comp_', True, 'hlsl'),
]
NUM_WAVES = 16
NUM_SHAPES = 16
WAVE_PARTS = [('init', 'init'), ('per_frame', 'per-frame'), ('per_point', 'per-point')]
SHAPE_PARTS = [('init', 'init'), ('per_frame', 'per-frame')]


def all_sections():
    """Every code section: (id, label, prefix, backtick, language)."""
    out = list(MAIN_SECTIONS)
    for i in range(NUM_WAVES):
        for p, lab in WAVE_PARTS:
            out.append(('wave%d_%s' % (i, p), 'Wave %d %s' % (i, lab), 'wave_%d_%s' % (i, p), False, 'eel'))
    for i in range(NUM_SHAPES):
        for p, lab in SHAPE_PARTS:
            out.append(('shape%d_%s' % (i, p), 'Shape %d %s' % (i, lab), 'shape_%d_%s' % (i, p), False, 'eel'))
    return out


SECTIONS = {s[0]: s for s in all_sections()}
PREFIX_TO_SECTION = {s[2]: s[0] for s in all_sections()}

# ---------------------------------------------------------------- canonical key order
# (where a key that is not in the file yet is inserted: after the last key that comes before it
# in the order MilkDrop writes presets)
HEADER_KEYS = ('MILKDROP_PRESET_VERSION', 'PSVERSION', 'PSVERSION_WARP', 'PSVERSION_COMP')
_CODE_RANK = {'per_frame_init_': 4, 'per_frame_': 5, 'per_pixel_': 6, 'warp_': 7, 'comp_': 8, 'common_': 9}


def key_rank(key):
    if key in HEADER_KEYS:
        return (0, HEADER_KEYS.index(key))
    m = re.match(r'wavecode_(\d+)_', key)
    if m:
        return (2, int(m.group(1)), 0)
    m = re.match(r'wave_(\d+)_(init|per_frame|per_point)\d+\Z', key)
    if m:
        return (2, int(m.group(1)), 1 + ['init', 'per_frame', 'per_point'].index(m.group(2)))
    m = re.match(r'shapecode_(\d+)_', key)
    if m:
        return (3, int(m.group(1)), 0)
    m = re.match(r'shape_(\d+)_(init|per_frame)\d+\Z', key)
    if m:
        return (3, int(m.group(1)), 1 + ['init', 'per_frame'].index(m.group(2)))
    m = re.match(r'buf([A-D])_(\d+|format|mipmap|scale)\Z', key)
    if m:
        return (10, 'ABCD'.index(m.group(1)), 1 if m.group(2).isdigit() else 0)
    m = re.match(r'(per_frame_init_|per_frame_|per_pixel_|warp_|comp_|common_)\d+\Z', key)
    if m:
        return (_CODE_RANK[m.group(1)],)
    return (1,)


# number of decimals MilkDrop writes for a value (vis_milk2 CState::Export)
_DEC5 = {'zoom', 'rot', 'dx', 'dy', 'warp', 'sx', 'sy', 'fZoomExponent'}


def format_value(key, value):
    if isinstance(value, bool):
        return '1' if value else '0'
    if isinstance(value, int):
        return str(value)
    tail = key.rsplit('_', 1)[-1]
    if key in _DEC5 or (key.startswith(('wavecode_', 'shapecode_')) and tail in
                        ('scaling', 'smoothing', 'rad', 'ang', 'tex_ang', 'tex_zoom')):
        return '%.5f' % value
    return '%.3f' % value


class Part:
    """One preset: a list of [text, ending] lines.  Lines inside [SPRITEn_BEGIN] ... [SPRITEn_END]
    belong to the sprite and are not keys of the preset."""

    def __init__(self, text):
        bits = LINE_RE.split(text)
        self.lines = []
        for i in range(0, len(bits), 2):
            end = bits[i + 1] if i + 1 < len(bits) else ''
            self.lines.append([bits[i], end])
        # a text ending with a line ending leaves an empty last element: drop it
        if len(self.lines) > 1 and self.lines[-1] == ['', '']:
            self.lines.pop()
        elif self.lines == [['', '']]:
            self.lines = []
        ends = [e for _, e in self.lines if e]
        self.eol = max(set(ends), key=ends.count) if ends else '\n'
        self._cache = None

    def _dirty(self):
        self._cache = None

    def text(self):
        return ''.join(t + e for t, e in self.lines)

    # ------------------------------------------------------------ keys
    def _sprite_mask(self):
        mask = []
        inside = False
        for t, _ in self.lines:
            s = t.strip()
            if re.match(r'\[SPRITE\d+_BEGIN\]\Z', s):
                inside = True
                mask.append(True)
                continue
            mask.append(inside)
            if re.match(r'\[SPRITE\d+_END\]\Z', s):
                inside = False
        return mask

    def entries(self):
        """(index, key, value) of the preset's key=value lines, in file order."""
        if self._cache is not None:
            return self._cache
        out = []
        mask = self._sprite_mask()
        for i, (t, _) in enumerate(self.lines):
            if mask[i]:
                continue
            m = KEY_RE.match(t)
            if m:
                out.append((i, m.group(1), m.group(2)))
        self._cache = out
        return out

    def index(self, key):
        for i, k, _ in self.entries():
            if k == key:
                return i
        return -1

    def get(self, key, default=None):
        for _, k, v in self.entries():
            if k == key:
                return v
        return default

    def get_float(self, key, default=0.0):
        v = self.get(key)
        if v is None:
            return default
        try:
            return float(v.strip())
        except ValueError:
            m = re.match(r'\s*[-+]?[0-9]*\.?[0-9]+([eE][-+]?\d+)?', v)
            return float(m.group(0)) if m else default

    def set(self, key, value):
        """Sets a value (a str is written as is). Returns True if the text changed."""
        sval = value if isinstance(value, str) else format_value(key, value)
        i = self.index(key)
        if i >= 0:
            new = '%s=%s' % (key, sval)
            if self.lines[i][0] == new:
                return False
            self.lines[i][0] = new
            self._dirty()
            return True
        self._insert([key + '=' + sval], key_rank(key))
        return True

    def remove(self, key):
        i = self.index(key)
        if i >= 0:
            del self.lines[i]
            self._dirty()
            return True
        return False

    def _insert_pos(self, rank):
        pos = None
        first_key = None
        for i, k, _ in self.entries():
            if first_key is None:
                first_key = i
            if key_rank(k) <= rank:
                pos = i + 1
        if pos is None:
            # before the first key that comes after it, else at the end of the preset part
            if first_key is not None:
                for i, k, _ in self.entries():
                    if key_rank(k) > rank:
                        return i
            mask = self._sprite_mask()
            for i, inside in enumerate(mask):
                if inside:
                    return i
            return len(self.lines)
        return pos

    def _insert(self, texts, rank):
        pos = self._insert_pos(rank)
        if pos > 0 and pos == len(self.lines) and self.lines and not self.lines[-1][1]:
            self.lines[-1][1] = self.eol        # the last line had no line ending
        for n, t in enumerate(texts):
            self.lines.insert(pos + n, [t, self.eol])
        self._dirty()

    # ------------------------------------------------------------ code
    def get_code(self, prefix, backtick=False):
        vals = {}
        rx = re.compile(re.escape(prefix) + r'(\d+)\Z')
        for _, k, v in self.entries():
            m = rx.match(k)
            if m and int(m.group(1)) not in vals:
                vals[int(m.group(1))] = v
        out = []
        n = 1
        while n in vals:          # MilkDrop reads prefix1, prefix2, ... up to the first gap
            v = vals[n]
            if backtick and v.startswith('`'):
                v = v[1:]
            out.append(v)
            n += 1
        return '\n'.join(out)

    def has_code(self, prefix):
        return self.get(prefix + '1') is not None

    def set_code(self, prefix, text, backtick=False):
        """Replaces the code of a section (an empty text removes it). Returns True if changed."""
        if text == self.get_code(prefix, backtick) and (text or not self.has_code(prefix)):
            return False
        rx = re.compile(re.escape(prefix) + r'(\d+)\Z')
        idx = [i for i, k, _ in self.entries() if rx.match(k)]
        first = idx[0] if idx else None
        for i in reversed(idx):
            del self.lines[i]
        self._dirty()
        new = []
        if text != '':
            for n, line in enumerate(text.split('\n'), 1):
                new.append('%s%d=%s%s' % (prefix, n, '`' if backtick else '', line))
        if not new:
            return True
        if first is not None:
            for n, t in enumerate(new):
                self.lines.insert(first + n, [t, self.eol])
            self._dirty()
        else:
            self._insert(new, key_rank(prefix + '1'))
        return True

    # ------------------------------------------------------------ waves and shapes
    def _object_keys(self, kind, i):
        if kind == 'wave':
            rx = re.compile(r'(wavecode_%d_\w+|wave_%d_(init|per_frame|per_point)\d+)\Z' % (i, i))
        else:
            rx = re.compile(r'(shapecode_%d_\w+|shape_%d_(init|per_frame)\d+)\Z' % (i, i))
        return [(j, k, v) for j, k, v in self.entries() if rx.match(k)]

    def export_object(self, kind, i):
        """A custom wave / shape as the text of a .wave / .shape file (index 0, as MilkDrop 3's
        waves and shapes folders hold them)."""
        out = []
        for _, k, v in self._object_keys(kind, i):
            k0 = re.sub(r'^(wavecode|wave|shapecode|shape)_%d_' % i, r'\g<1>_0_', k)
            out.append('%s=%s' % (k0, v))
        return '\n'.join(out) + ('\n' if out else '')

    def import_object(self, kind, i, text):
        """Replaces wave / shape i with the keys of a .wave / .shape text (any index in it)."""
        lines = []
        for raw in LINE_RE.split(text)[::2]:
            m = KEY_RE.match(raw)
            if not m:
                continue
            k = re.sub(r'^(wavecode|wave|shapecode|shape)_\d+_', r'\g<1>_%d_' % i, m.group(1))
            if not k.startswith(('wavecode_', 'wave_') if kind == 'wave' else ('shapecode_', 'shape_')):
                continue
            lines.append('%s=%s' % (k, m.group(2)))
        if not lines:
            return False
        old = self._object_keys(kind, i)
        first = old[0][0] if old else None
        for j, _, _ in reversed(old):
            del self.lines[j]
        self._dirty()
        if first is not None:
            for n, t in enumerate(lines):
                self.lines.insert(first + n, [t, self.eol])
            self._dirty()
        else:
            self._insert(lines, (2 if kind == 'wave' else 3, i, 0))
        return True

    def object_enabled(self, kind, i):
        return self.get_float('%scode_%d_enabled' % (kind, i), 0) != 0

    # ------------------------------------------------------------ sprites
    def sprite_blocks(self):
        """{n: (first line, last line)} of the [SPRITEn_BEGIN] ... [SPRITEn_END] sections."""
        out = {}
        cur = None
        for i, (t, _) in enumerate(self.lines):
            s = t.strip()
            m = re.match(r'\[SPRITE(\d+)_BEGIN\]\Z', s)
            if m:
                cur = (int(m.group(1)), i)
                continue
            m = re.match(r'\[SPRITE(\d+)_END\]\Z', s)
            if m and cur:
                out[cur[0]] = (cur[1], i)
                cur = None
        return out

    def get_sprite(self, n):
        b = self.sprite_blocks().get(n)
        if not b:
            return None
        d = {}
        for t, _ in self.lines[b[0] + 1:b[1]]:
            m = KEY_RE.match(t)
            if m and m.group(1) not in d:
                d[m.group(1)] = m.group(2)
        return d

    def sprite_code(self, d, which):
        out, n = [], 1
        while ('%s_%d' % (which, n)) in d:
            out.append(d['%s_%d' % (which, n)])
            n += 1
        return '\n'.join(out)

    def set_sprite(self, n, d):
        """Writes sprite n (d: key -> str value, plus 'init' / 'code' texts); None removes it."""
        b = self.sprite_blocks().get(n)
        if d is None:
            if b:
                del self.lines[b[0]:b[1] + 1]
                self._dirty()
                return True
            return False
        body = []
        order = ['SpriteName', 'SpriteColorKey', 'SpriteLayer', 'SpriteBlend', 'SpriteAlpha', 'SpriteBurn',
                 'SpriteX', 'SpriteY', 'SpriteSX', 'SpriteSY', 'SpriteRot', 'SpriteSpeed', 'SpriteRepeatX',
                 'SpriteRepeatY']
        for k in order + sorted(k for k in d if k not in order and k not in ('init', 'code')
                                 and not re.match(r'(init|code)_\d+\Z', k)):
            if k in d:
                body.append('%s=%s' % (k, d[k]))
        for which in ('init', 'code'):
            txt = d.get(which)
            if txt is None:
                txt = self.sprite_code(d, which)
            if txt:
                for j, line in enumerate(txt.split('\n'), 1):
                    body.append('%s_%d=%s' % (which, j, line))
        block = ['[SPRITE%d_BEGIN]' % n] + body + ['[SPRITE%d_END]' % n]
        old = [t for t, _ in self.lines[b[0]:b[1] + 1]] if b else None
        if old == block:
            return False
        if b:
            del self.lines[b[0]:b[1] + 1]
            pos = b[0]
        else:
            pos = len(self.lines)
            others = self.sprite_blocks()
            for m, (s, e) in sorted(others.items()):
                if m > n:
                    pos = s
                    break
            if pos == len(self.lines) and self.lines and not self.lines[-1][1]:
                self.lines[-1][1] = self.eol
        for j, t in enumerate(block):
            self.lines.insert(pos + j, [t, self.eol])
        self._dirty()
        return True


class PresetDoc:
    """A preset file: one Part (.milk / .milk3) or two (.milk2, [PRESET1_BEGIN] ... [PRESET2_END])."""

    def __init__(self, text, path=None, name=None):
        self.path = path
        self.name = name
        self.encoding = 'utf-8'     # 'latin-1' for files that are not UTF-8 (the editor sets it)
        self.double = False
        self.pre, self.mid, self.post = '', '', ''
        self.parts = []
        m1 = re.search(r'^\[PRESET1_BEGIN\][^\r\n]*(\r\n|\n|\r)', text, re.M)
        e1 = re.search(r'^\[PRESET1_END\]', text, re.M)
        m2 = re.search(r'^\[PRESET2_BEGIN\][^\r\n]*(\r\n|\n|\r)', text, re.M)
        e2 = re.search(r'^\[PRESET2_END\]', text, re.M)
        if m1 and e1 and m2 and e2 and m1.end() <= e1.start() < m2.start() and m2.end() <= e2.start():
            self.double = True
            self.pre = text[:m1.end()]
            self.parts = [Part(text[m1.end():e1.start()]), Part(text[m2.end():e2.start()])]
            self.mid = text[e1.start():m2.end()]
            self.post = text[e2.start():]
        else:
            self.parts = [Part(text)]
        self.head = Part(self.pre) if self.double else None

    def text(self):
        if self.double:
            return self.head.text() + self.parts[0].text() + self.mid + self.parts[1].text() + self.post
        return self.parts[0].text()

    def part(self, n=0):
        return self.parts[min(n, len(self.parts) - 1)]

    def is_milk3(self, n=None):
        parts = self.parts if n is None else [self.part(n)]
        for p in parts:
            for pre in ('common_', 'bufA_', 'bufB_', 'bufC_', 'bufD_'):
                if p.get_code(pre, True).strip():
                    return True
        return False

    def auto_ext(self):
        if self.double:
            return '.milk2'
        return '.milk3' if self.is_milk3() else '.milk'

    def part_text(self, n):
        return self.part(n).text()


# ---------------------------------------------------------------- effects (comp shader lines)
# The MilkDrop 3 manual: every effect is a line in the comp shader below "//MilkDrop3 <Name> Mode:".
# Same placement rules as the engine (effects.cpp): colour effects at the end of shader_body,
# geometry effects at its start; Shadertoy-style comps get the lines at the end of the text.
def effect_marker(name):
    return '//MilkDrop3 %s Mode:' % name


def find_effect(text, name):
    """(start, end) character range of the marker line and the effect line, or None."""
    m = effect_marker(name)
    pos = 0
    while True:
        p = text.find(m, pos)
        if p < 0:
            return None
        ls = p
        while ls > 0 and text[ls - 1] in ' \t':
            ls -= 1
        if ls == 0 or text[ls - 1] == '\n':
            e1 = text.find('\n', p)
            if e1 < 0:
                return ls, len(text)
            e2 = text.find('\n', e1 + 1)
            return ls, (len(text) if e2 < 0 else e2 + 1)
        pos = p + len(m)


def has_effect(text, name):
    return find_effect(text, name) is not None


def effect_line(text, name):
    r = find_effect(text, name)
    if not r:
        return ''
    seg = text[r[0]:r[1]]
    parts = seg.split('\n')
    return parts[1].rstrip('\r') if len(parts) > 1 else ''


def remove_effect(text, name):
    while True:
        r = find_effect(text, name)
        if not r:
            return text
        text = text[:r[0]] + text[r[1]:]


def add_effect(text, name, body, top):
    sb = text.find('shader_body')
    ins = effect_marker(name) + '\n' + body + '\n'
    if sb < 0:
        if 'mainImage' not in text:
            return None
        if text and not text.endswith('\n'):
            text += '\n'
        return text + ins
    op = text.find('{', sb)
    cl = text.rfind('}')
    if op < 0 or cl < op:
        return None
    if top:
        at = op + 1
        if at < len(text) and text[at] == '\n':
            at += 1
        return text[:at] + ins + text[at:]
    ls = cl
    while ls > 0 and text[ls - 1] != '\n':
        ls -= 1
    return text[:ls] + ins + text[ls:]


def set_effect(text, name, body, top=False):
    """Sets (body) or removes (None) an effect; returns the new text or None if it cannot go in."""
    t = remove_effect(text, name)
    if body is None:
        return t
    return add_effect(t, name, body, top)


# ---------------------------------------------------------------- engine error messages
_EEL_ERR = re.compile(r'((?:per_frame_init_|per_frame_|per_pixel_)|wave_\d+_(?:init|per_frame|per_point)|'
                      r'shape_\d+_(?:init|per_frame))(\d+):\s*(.*)')
_SH_ERR = re.compile(r'\b(warp|comp|bufA|bufB|bufC|bufD|common)\((\d+)\):\s*(.*)')
_LABEL_PREFIX = {'warp': 'warp_', 'comp': 'comp_', 'bufA': 'bufA_', 'bufB': 'bufB_', 'bufC': 'bufC_',
                 'bufD': 'bufD_', 'common': 'common_'}


def parse_errors(text):
    """Engine error lines -> [(section id or None, line or 0, message, full line)]; the same error
    seen in several passes (Common code is compiled into every shader) is listed once."""
    out = []
    seen = set()
    for line in (text or '').splitlines():
        if not line.strip() or line in seen:
            continue
        seen.add(line)
        m = _SH_ERR.search(line)
        if m:
            out.append((PREFIX_TO_SECTION.get(_LABEL_PREFIX[m.group(1)]), int(m.group(2)), m.group(3), line))
            continue
        m = _EEL_ERR.search(line)
        if m:
            out.append((PREFIX_TO_SECTION.get(m.group(1)), int(m.group(2)), m.group(3), line))
            continue
        sec = None
        low = line.lower()
        if 'per-frame init' in low:
            sec = 'init'
        elif 'warp shader' in low:
            sec = 'warp'
        elif 'composite shader' in low:
            sec = 'comp'
        out.append((sec, 0, line.split('": ', 1)[-1], line))
    uniq, keys = [], set()
    for e in out:
        if e[:3] not in keys:
            keys.add(e[:3])
            uniq.append(e)
    return uniq


def semantic_items(text):
    """For round-trip tests: the preset as {key: value} per part plus the code texts (values
    compared as numbers where both are numbers)."""
    doc = PresetDoc(text)
    out = []
    for p in doc.parts:
        d = {}
        for _, k, v in p.entries():
            d.setdefault(k, v.strip())
        out.append(d)
    return out
