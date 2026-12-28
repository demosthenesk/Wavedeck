"""MilkDrop 3 window helpers: user data (saved presets, favourites, ratings, playlists),
messages.ini, and the overlays drawn over the picture (help, preset list, mash-up menu, values).

The behaviour follows the MilkDrop 3 manual; everything here is Wavedeck's own code.  Nothing is
ever written into the user's preset collections: saved presets, favourites, ratings and playlists
live under ~/.local/share/wavedeck/md3/.
"""
import json
import math
import os
import random
import re
import shutil
import time

import cairo

HERE = os.path.dirname(os.path.abspath(__file__))
PRESET_EXT = ('.milk', '.milk2', '.milk3', '.mil')
IMAGE_EXT = ('.png', '.jpg', '.jpeg', '.bmp', '.gif', '.tga', '.dds')

# list colours, as in the MilkDrop 3 preset list: .milk2 and .milk3 have their own colour
LIST_COLOURS = {
    '.milk': (1.0, 1.0, 1.0),
    '.mil': (0.85, 0.85, 0.85),
    '.milk2': (1.0, 0.78, 0.35),
    '.milk3': (0.45, 0.85, 1.0),
}
LIST_FILTERS = [('.milk', '.mil'), ('.milk2',), ('.milk3',), None]
FILTER_NAMES = ['.milk', '.milk2', '.milk3', 'all']

FPS_STEPS = [30, 60, 90, 120, 144, 240, 360, 0]                      # F2 (0 = unlimited)
DURATION_STEPS = [15, 30, 60, 120, 180, 0]                           # F3 (0 = unlimited)
BLEND_STEPS = [0.25, 0.5, 1, 2, 3, 5, 10, 15, 20, 30, 45, 60]        # B
DIRECTION_NAMES = ['inward', 'outward', 'automatic']
WINDOW_MODES = ['normal', 'always on top', 'always on top, borderless']
BLEND_NAMES = ['blend', 'decal', 'additive', 'srccolor', 'colorkey', 'multiplicative', 'subtractive',
               'invert', 'cut-off', 'darken', 'vivid']
MASH_PARTS = ['general / post-processing', 'motion + equations', 'waves, shapes, vectors', 'warp shader',
              'composite shader']
COLOR_EFFECTS = ['Solarize', 'Invert', 'Monochrome', 'Burn', 'Blow', 'Rainbow', 'Shadows']
GEOMETRY_EFFECTS = [('Lava', 'Lava'), ('Zoom', 'Zoom'), ('Rotate', 'Rotate'), ('RadX', 'RadX'), ('RadY', 'RadY'),
                    ('Flip', 'Flip'), ('Vertical flip', 'VerticalFlip'), ('Horizontal flip', 'HorizontalFlip'),
                    ('Split', 'Split'), ('Multiplicate', 'Multiplicate')]


def data_dir():
    base = os.environ.get('XDG_DATA_HOME') or os.path.join(os.path.expanduser('~'), '.local', 'share')
    return os.path.join(base, 'wavedeck', 'md3')


def config_dir():
    base = os.environ.get('XDG_CONFIG_HOME') or os.path.join(os.path.expanduser('~'), '.config')
    return os.path.join(base, 'wavedeck', 'md3')


def user_dir(name):
    d = os.path.join(data_dir(), name)
    try:
        os.makedirs(d, exist_ok=True)
    except OSError:
        pass
    return d


def bundled_presets():
    return os.path.join(HERE, 'data', 'md3-presets')


def unique_path(folder, stem, ext):
    """A new file name in folder that does not exist yet (never overwrites)."""
    stem = re.sub(r'[/\\\x00]', '_', stem).strip() or 'preset'
    stem = stem[:180]
    p = os.path.join(folder, stem + ext)
    n = 2
    while os.path.exists(p):
        p = os.path.join(folder, '%s (%d)%s' % (stem, n, ext))
        n += 1
    return p


def preset_kind(path):
    low = path.lower()
    for ext in ('.milk2', '.milk3', '.milk', '.mil'):
        if low.endswith(ext):
            return ext
    return ''


# ---------------------------------------------------------------------- ratings
class Ratings:
    """Preset ratings (0-5) in ~/.local/share/wavedeck/md3/ratings.json, keyed by file path."""

    def __init__(self):
        self.path = os.path.join(data_dir(), 'ratings.json')
        self.data = {}
        try:
            with open(self.path, 'r', encoding='utf-8') as f:
                self.data = json.load(f)
        except (OSError, ValueError):
            self.data = {}

    def get(self, path, default=3.0):
        try:
            return float(self.data.get(path, default))
        except (TypeError, ValueError):
            return default

    def change(self, path, delta, default=3.0):
        v = max(0.0, min(5.0, round(self.get(path, default) + delta)))
        self.data[path] = v
        try:
            os.makedirs(os.path.dirname(self.path), exist_ok=True)
            tmp = self.path + '.tmp'
            with open(tmp, 'w', encoding='utf-8') as f:
                json.dump(self.data, f, indent=0, ensure_ascii=False)
            os.replace(tmp, self.path)
        except OSError:
            pass
        return v


# ---------------------------------------------------------------------- playlists
class Playlist:
    """'e' adds the current preset to ~/.local/share/wavedeck/md3/playlists/playlist.txt,
    'E' removes the last one added."""

    def __init__(self):
        self.path = os.path.join(user_dir('playlists'), 'playlist.txt')

    def items(self):
        return read_playlist(self.path)

    def add(self, preset):
        items = self.items()
        items.append(preset)
        self._write(items)
        return len(items)

    def remove_last(self):
        items = self.items()
        if not items:
            return None
        last = items.pop()
        self._write(items)
        return last

    def _write(self, items):
        try:
            with open(self.path, 'w', encoding='utf-8', errors='surrogateescape') as f:
                f.write('# Wavedeck MilkDrop 3 playlist: one preset per line (full path, or relative to this file)\n')
                for p in items:
                    f.write(p + '\n')
        except OSError:
            pass


def read_playlist(path):
    """A playlist .txt: one preset per line (absolute, or relative to the file; Windows paths ok)."""
    out = []
    base = os.path.dirname(path)
    try:
        with open(path, 'r', encoding='utf-8', errors='surrogateescape') as f:
            for line in f:
                line = line.strip().strip('"')
                if not line or line.startswith('#') or line.startswith(';'):
                    continue
                line = line.replace('\\', '/')
                p = line if os.path.isabs(line) else os.path.join(base, line)
                if not os.path.exists(p):
                    # "presets/foo.milk" next to the Milkdrop3 folder, or just the file name
                    alt = os.path.join(base, os.path.basename(line))
                    if os.path.exists(alt):
                        p = alt
                if os.path.exists(p) and p.lower().endswith(PRESET_EXT):
                    out.append(p)
    except OSError:
        pass
    return out


# ---------------------------------------------------------------------- saving
def fix_sprite_paths(text):
    """Sprite pictures given with a full path are copied to ~/.local/share/wavedeck/md3/sprites/
    and referred to as sprites\\<file>, as MilkDrop 3 does."""
    sprites = user_dir('sprites')

    def fix(m):
        val = m.group(1).strip()
        if os.path.isabs(val) and os.path.isfile(val):
            dst = os.path.join(sprites, os.path.basename(val))
            if not os.path.exists(dst):
                try:
                    shutil.copy2(val, dst)
                except OSError:
                    return m.group(0)
            return 'SpriteName=sprites\\' + os.path.basename(val) + ('\r' if m.group(1).endswith('\r') else '')
        return m.group(0)
    return re.sub(r'(?m)^SpriteName=(.*)$', fix, text)


def save_preset_text(text, name, double):
    """Writes a preset exported by the engine into ~/.local/share/wavedeck/md3/presets/ (sprite
    pictures with a full path are copied, see fix_sprite_paths).  Returns the new file's path."""
    folder = user_dir('presets')
    text = fix_sprite_paths(text)
    # a preset with Common or buffer code is a .milk3 (MilkDrop 3.40)
    milk3 = re.search(r'(?m)^(common|buf[A-D])_1=', text) is not None
    path = unique_path(folder, name, '.milk2' if double else ('.milk3' if milk3 else '.milk'))
    with open(path, 'w', encoding='utf-8', errors='surrogateescape') as f:
        f.write(text)
    return path


def add_favorite(path):
    if not path or not os.path.isfile(path):
        return None
    folder = user_dir('favorites')
    stem, ext = os.path.splitext(os.path.basename(path))
    dst = os.path.join(folder, os.path.basename(path))
    if os.path.exists(dst):
        return dst
    shutil.copy2(path, dst)
    return dst


def trash_file(path):
    """Moves a file to the desktop trash (Gio).  Returns None or an error text."""
    from gi.repository import Gio, GLib
    try:
        Gio.File.new_for_path(path).trash(None)
        return None
    except GLib.Error as ex:
        return ex.message


# ---------------------------------------------------------------------- sprites.ini / messages.ini
SPRITES_INI_TEMPLATE = """; Wavedeck MilkDrop 3 - sprites for the number keys (00-99).
; Type two digits while the MilkDrop 3 window has the focus to show a sprite ("K" switches the
; number keys between sprites and messages, "*" cancels the digits typed so far).
;
; One section per sprite:  [imgNN]  with NN = 00..99
;   img=<picture>          jpg, png, gif, bmp; a full path, or relative to this file's folder
;                          (Windows paths such as sprites\\logo.png work too)
;   colorkey=0xRRGGBB      the colour that becomes transparent with blendmode 4
;   init_1=..., init_2=... code run once when the sprite appears
;   code_1=..., code_2=... code run every frame
; Variables: x, y (0..1, centre of the sprite), sx, sy (size), rot, flipx, flipy, repeatx,
; repeaty, r, g, b, a, blendmode (0 blend, 1 decal, 2 additive, 3 srccolor, 4 colorkey,
; 5 multiplicative, 6 subtractive, 7 invert, 8 cut-off, 9 darken, 10 vivid), burn, done
; (set done=1 to remove the sprite); read-only: time, frame, fps, bass, mid, treb, bass_att,
; mid_att, treb_att.

[img00]
img=wavedeck-logo.png
init_1=blendmode = 2;
code_1=rot = time*0.2;
code_2=sx = 0.35 + 0.03*bass_att; sy = sx;

[img01]
img=wavedeck-logo.png
code_1=x = 0.5 + 0.3*sin(time*0.7); y = 0.5 + 0.2*cos(time*0.9);
code_2=sx = 0.2; sy = 0.2; a = 0.8;
"""

MESSAGES_INI_TEMPLATE = """; Wavedeck MilkDrop 3 - messages for the number keys (00-99).
; Press "K" to switch the number keys to messages, then type two digits.
;
; [fontNN]: face=, bold=0/1, ital=0/1, r=, g=, b= (0-255)
; [messageNN]: text=, font=NN, size=0..100 (relative to the window), x=, y= (0..1, centre),
;   randx=, randy= (random offset), growth= (size at the end / size at the start),
;   time= (seconds on screen), fade= (part of the time spent fading in and out),
;   r=, g=, b=, randr=, randg=, randb=, face=, bold=, ital= (override the font)

[font00]
face=Sans
bold=1
r=255
g=255
b=255

[message00]
text=Wavedeck
font=00
size=60
x=0.5
y=0.5
growth=1.4
time=3
fade=0.3

[message01]
text=MilkDrop 3 on Linux
font=00
size=35
y=0.8
randx=0.1
r=255
g=210
b=120
time=4
"""


def ini_sections(path):
    """A minimal Windows-INI reader: {section_lower: {key_lower: value}}."""
    out = {}
    cur = None
    try:
        with open(path, 'r', encoding='utf-8', errors='replace') as f:
            for line in f:
                s = line.strip()
                if not s or s.startswith(';') or s.startswith('#'):
                    continue
                if s.startswith('[') and s.endswith(']'):
                    cur = out.setdefault(s[1:-1].strip().lower(), {})
                elif cur is not None and '=' in s:
                    k, _, v = s.partition('=')
                    cur[k.strip().lower()] = v.strip()
    except OSError:
        pass
    return out


def ensure_templates():
    """Example sprites.ini / messages.ini (and the picture they use) in ~/.config/wavedeck/md3/."""
    d = config_dir()
    try:
        os.makedirs(d, exist_ok=True)
        for name, text in (('sprites.ini', SPRITES_INI_TEMPLATE), ('messages.ini', MESSAGES_INI_TEMPLATE)):
            p = os.path.join(d, name)
            if not os.path.exists(p):
                with open(p, 'w', encoding='utf-8') as f:
                    f.write(text)
        logo = os.path.join(d, 'wavedeck-logo.png')
        png = os.path.join(HERE, 'data', 'wavedeck-256.png')
        if not os.path.exists(logo) and os.path.exists(png):
            shutil.copyfile(png, logo)
    except Exception:
        pass
    return d


def find_ini(name, preset_folders):
    """sprites.ini / messages.ini: next to (or inside) a preset folder, else Wavedeck's own."""
    for f in preset_folders:
        for cand in (os.path.join(f, name), os.path.join(os.path.dirname(f.rstrip('/')), name)):
            if os.path.isfile(cand):
                return cand
    for d in (config_dir(), data_dir()):
        p = os.path.join(d, name)
        if os.path.isfile(p):
            return p
    return None


class Message:
    def __init__(self, spec, fonts, w_seed=None):
        self.text = spec.get('text', '')
        font = fonts.get('font%02d' % int(_num(spec.get('font', '0'), 0)), {})
        def pick(k, d):
            return spec.get(k, font.get(k, d))
        self.face = pick('face', 'Sans') or 'Sans'
        self.bold = int(_num(pick('bold', '0'), 0)) == 1
        self.ital = int(_num(pick('ital', '0'), 0)) == 1
        rnd = lambda k: random.uniform(-1, 1) * _num(spec.get(k, '0'), 0)
        self.rgb = [max(0, min(255, _num(pick(c, '255'), 255) + rnd('rand' + c))) / 255.0 for c in 'rgb']
        self.size = _num(spec.get('size', '50'), 50)
        self.x = _num(spec.get('x', '0.5'), 0.5) + rnd('randx')
        self.y = _num(spec.get('y', '0.5'), 0.5) + rnd('randy')
        self.growth = _num(spec.get('growth', '1'), 1)
        self.time = max(0.1, _num(spec.get('time', '1.5'), 1.5))
        self.fade = max(0.0, min(0.5, _num(spec.get('fade', '0.2'), 0.2)))
        self.t0 = time.time()

    def alive(self):
        return time.time() - self.t0 < self.time

    def draw(self, cr, w, h):
        t = (time.time() - self.t0) / self.time
        if t >= 1:
            return
        a = 1.0
        if self.fade > 0:
            if t < self.fade:
                a = t / self.fade
            elif t > 1 - self.fade:
                a = (1 - t) / self.fade
        scale = 1 + (self.growth - 1) * t
        px = max(8.0, h * self.size / 100.0 * 0.25 * scale)
        cr.save()
        cr.select_font_face(self.face, cairo.FONT_SLANT_ITALIC if self.ital else cairo.FONT_SLANT_NORMAL,
                            cairo.FONT_WEIGHT_BOLD if self.bold else cairo.FONT_WEIGHT_NORMAL)
        cr.set_font_size(px)
        lines = self.text.replace('//', '\n').split('\n')
        heights = px * 1.2
        y0 = self.y * h - heights * (len(lines) - 1) / 2.0
        for i, line in enumerate(lines):
            ext = cr.text_extents(line)
            x = self.x * w - ext.width / 2 - ext.x_bearing
            y = y0 + i * heights - ext.height / 2 - ext.y_bearing
            cr.set_source_rgba(0, 0, 0, 0.6 * a)
            cr.move_to(x + px * 0.05, y + px * 0.05)
            cr.show_text(line)
            cr.set_source_rgba(self.rgb[0], self.rgb[1], self.rgb[2], a)
            cr.move_to(x, y)
            cr.show_text(line)
        cr.restore()


def _num(s, d):
    try:
        return float(str(s).strip())
    except (TypeError, ValueError):
        return d


def load_message(ini_path, num):
    secs = ini_sections(ini_path)
    spec = secs.get('message%02d' % num)
    if not spec or not spec.get('text'):
        return None
    return Message(spec, secs)


# ---------------------------------------------------------------------- drawing helpers
def text_box(cr, lines, x, y, size=13, colours=None, bg=(0, 0, 0, 0.62), pad=8, max_w=None, align='left',
             font='Monospace'):
    """Draws lines of text in a translucent box; returns (w, h)."""
    cr.save()
    cr.select_font_face(font, cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
    cr.set_font_size(size)
    fe = cr.font_extents()
    lh = fe[2] + 1
    widths = [cr.text_extents(l).x_advance for l in lines] or [0]
    bw = min(max(widths), max_w) if max_w else max(widths)
    bh = lh * len(lines)
    if align == 'right':
        x = x - bw - 2 * pad
    elif align == 'center':
        x = x - bw / 2 - pad
    if bg:
        cr.set_source_rgba(*bg)
        cr.rectangle(x, y, bw + 2 * pad, bh + 2 * pad)
        cr.fill()
    for i, l in enumerate(lines):
        c = colours[i] if colours and i < len(colours) and colours[i] else (1, 1, 1)
        cr.set_source_rgb(*c[:3])
        cr.move_to(x + pad, y + pad + fe[0] + i * lh)
        cr.show_text(l)
    cr.restore()
    return bw + 2 * pad, bh + 2 * pad


HELP_KEYS = [
    ('F1', 'show / hide this help'), ('Alt+Enter', 'fullscreen (or double-click)'), ('Esc', 'close menu / list, leave fullscreen'),
    ('Ctrl+Insert', 'save all options'), ('Space', 'blend softly to the next preset'), ('H', 'cut instantly to the next preset'),
    ('Backspace', 'back to the previous preset'), ('` ~ ScrollLock', 'lock / unlock the preset'), ('r', 'random / sequential order'),
    ('L', 'preset list (type to search)'), ('F', 'list filter .milk/.milk2/.milk3/all'), ('S', 'save as a new preset'),
    ('D', 'lock comp / warp / both / none'), ('e / E', 'add to / remove last from the playlist'), ('+ / -', 'rate the preset'),
    ('Ctrl+Delete', 'delete mode (then Delete: to the trash)'), ('c / C', 'new random colours / back (3 steps)'),
    ('a / A', 'mini mash-up / back (3 steps)'), ('z / Z', 'deep mash-up / back (3 steps)'), ('M', 'mash-up menu'),
    ('! / @', 'random warp / comp shader'), ('F2', 'max FPS 30..360, unlimited'), ('F3', 'time between presets'),
    ('F4 F5 F6', 'show name / FPS / rating'), ('F7', 'on top, borderless, normal'), ('F8', 'hard cuts on the music 1-7, off'),
    ('F9', 'double-preset mode'), ('F11', 'effects: solarize ... multiplicate, off'), ('p', 'next blending pattern'),
    ('P / ;', 'force the blend progress +5% / release'), (':', 'reverse the order of the patterns'), ('u', 'swap preset 1 and 2'),
    ('U', 'direction: inward, outward, automatic'), ('o', 'new random values for the pattern'),
    ('b', 'block the current preset (double mode)'), ('B', 'blend time 0.25 .. 60 s'), ('N', 'live values, q variables, off'),
    ('w / W', 'next / previous waveform'), ('K', 'number keys: sprites / messages'), ('00-99', 'show sprite or message'),
    ('*', 'cancel the digits'), ('j / J', 'sprite blend mode'), ('g', 'unblock a preset sprite'),
    ('Delete', 'remove the newest sprite'), ('Shift+Delete', 'remove the oldest sprite'),
    ('Ctrl+Shift+Del / Ctrl+K', 'remove all sprites'), ('Ctrl+T', 'stop the message / song title'),
    ('Ctrl+Left/Right', 'previous / next track'), ('Ctrl+Up/Down', 'forward / back 5 seconds'),
    ('Alt+K', 'MilkDrop 3 settings'), ('right-drag / wheel', 'move / resize the sprite'),
    ('drop files', 'presets, playlists, folders, pictures'),
]


def draw_help(cr, w, h):
    size = max(10, min(14, int(h / 52)))
    half = (len(HELP_KEYS) + 1) // 2
    cols = [HELP_KEYS[:half], HELP_KEYS[half:]]
    lines_all = []
    for col in cols:
        lines_all.append(['%-24s %s' % (k, d) for k, d in col])
    cr.save()
    cr.select_font_face('Monospace', cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
    cr.set_font_size(size)
    colw = max(cr.text_extents(l).x_advance for l in lines_all[0] + lines_all[1]) + 24
    cr.restore()
    total = colw * 2
    x0 = max(4, (w - total) / 2)
    y0 = max(4, (h - (half + 2) * (size + 4)) / 2)
    text_box(cr, ['MilkDrop 3 - keys (Wavedeck)'], x0, y0 - size * 2.4, size + 2, bg=(0, 0, 0, 0.75))
    for i, col in enumerate(lines_all):
        text_box(cr, col, x0 + i * colw, y0, size, bg=(0, 0, 0, 0.75))


# ---------------------------------------------------------------------- preset list (L)
class PresetList:
    """The MilkDrop 3 preset list, drawn over the picture: type to search, F filters by type."""

    def __init__(self, presets, current=None, filt=3):
        self.all = presets
        self.names = [os.path.basename(p) for p in presets]
        self.lower = [n.lower() for n in self.names]
        self.kind = [preset_kind(p) for p in presets]
        self.search = ''
        self.filt = filt
        self.sel = 0
        self.top = 0
        self.items = []
        self._refilter(current)

    def _refilter(self, keep=None):
        s = self.search.lower()
        allowed = LIST_FILTERS[self.filt]
        low, kind = self.lower, self.kind
        if not s and allowed is None:
            self.items = list(range(len(self.all)))
        else:
            self.items = [i for i in range(len(low)) if (not s or s in low[i]) and (allowed is None or kind[i] in allowed)]
        self.sel = 0
        if keep:
            try:
                k = self.all.index(keep)
                if k in self.items:
                    # (binary search would need a sorted index; items are in list order)
                    import bisect
                    self.sel = bisect.bisect_left(self.items, k)
            except ValueError:
                pass
        self.top = max(0, self.sel - 5)

    def type_char(self, ch):
        self.search += ch
        self._refilter()

    def backspace(self):
        if self.search:
            self.search = self.search[:-1]
            self._refilter()

    def clear_search(self):
        if not self.search:
            return False
        self.search = ''
        self._refilter()
        return True

    def cycle_filter(self):
        self.filt = (self.filt + 1) % len(LIST_FILTERS)
        cur = self.current()
        self._refilter(cur)

    def move(self, d, page=1):
        if not self.items:
            return
        self.sel = max(0, min(len(self.items) - 1, self.sel + d))

    def home(self):
        self.sel = 0

    def end(self):
        self.sel = max(0, len(self.items) - 1)

    def current(self):
        if not self.items or self.sel >= len(self.items):
            return None
        return self.all[self.items[self.sel]]

    def remove(self, path):
        try:
            k = self.all.index(path)
        except ValueError:
            return
        # (the window owns self.all; it removes the entry there)
        self.names.pop(k)
        self.lower.pop(k)
        self.kind.pop(k)
        cur = self.sel
        self._refilter()
        self.sel = min(cur, max(0, len(self.items) - 1))

    def draw(self, cr, w, h):
        size = max(10, min(15, int(h / 44)))
        lh = size + 5
        rows = max(3, int((h - 90) / lh))
        if self.sel < self.top:
            self.top = self.sel
        if self.sel >= self.top + rows:
            self.top = self.sel - rows + 1
        x, y = 14, 14
        bw = min(w - 28, 900)
        cr.save()
        cr.set_source_rgba(0, 0, 0, 0.72)
        cr.rectangle(x - 6, y - 6, bw + 12, (rows + 2) * lh + 16)
        cr.fill()
        cr.select_font_face('Sans', cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        cr.set_font_size(size)
        cr.set_source_rgb(1, 1, 0.6)
        head = 'Presets: %d of %d   filter: %s   search: %s_' % (len(self.items), len(self.all),
                                                                FILTER_NAMES[self.filt], self.search)
        cr.move_to(x, y + size)
        cr.show_text(head)
        cr.select_font_face('Sans', cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
        for r in range(rows):
            k = self.top + r
            if k >= len(self.items):
                break
            i = self.items[k]
            yy = y + (r + 2) * lh
            if k == self.sel:
                cr.set_source_rgba(0.25, 0.45, 0.9, 0.85)
                cr.rectangle(x - 4, yy - size, bw + 8, lh)
                cr.fill()
            cr.set_source_rgb(*LIST_COLOURS.get(self.kind[i], (1, 1, 1)))
            cr.move_to(x, yy)
            name = self.names[i]
            while cr.text_extents(name).x_advance > bw and len(name) > 8:
                name = name[:-4] + '...'
            cr.show_text(name)
        cr.set_source_rgb(0.7, 0.7, 0.7)
        cr.move_to(x, y + (rows + 2) * lh)
        cr.set_font_size(size - 2)
        cr.show_text('Enter load  Space soft  Insert rename  Delete delete  F filter  Esc clear / close')
        cr.restore()


# ---------------------------------------------------------------------- mash-up menu (M)
class MashMenu:
    """Five parts, each from a preset of the list: 1-5 choose the part, Up/Down choose the preset,
    h a random preset for this part, H for all parts, Enter applies, S saves, Esc closes."""

    def __init__(self, presets, current=None):
        self.presets = [p for p in presets if not p.lower().endswith('.milk3')]
        idx = self.presets.index(current) if current in self.presets else 0
        self.sel = [idx] * 5
        self.changed = [False] * 5
        self.part = 0

    def move(self, d):
        if not self.presets:
            return
        self.sel[self.part] = max(0, min(len(self.presets) - 1, self.sel[self.part] + d))
        self.changed[self.part] = True

    def random_part(self, all_parts=False):
        if not self.presets:
            return
        for p in (range(5) if all_parts else [self.part]):
            self.sel[p] = random.randrange(len(self.presets))
            self.changed[p] = True

    def paths(self):
        return [self.presets[self.sel[p]] if self.changed[p] and self.presets else None for p in range(5)]

    def draw(self, cr, w, h):
        size = max(10, min(15, int(h / 40)))
        lines = ['Mash-up: 1-5 part, Up/Down preset, h random part, H random all, Enter apply, S save, Esc close', '']
        cols = [(1, 1, 0.6), None]
        for p in range(5):
            name = os.path.basename(self.presets[self.sel[p]]) if self.presets else '-'
            mark = '>' if p == self.part else ' '
            lines.append('%s %d %-26s %s%s' % (mark, p + 1, MASH_PARTS[p], name if self.changed[p] else '(current preset)',
                                                '' if self.changed[p] else ''))
            cols.append((0.55, 0.8, 1.0) if p == self.part else (1, 1, 1))
        text_box(cr, lines, 14, 14, size, colours=cols, bg=(0, 0, 0, 0.75), max_w=w - 40)
