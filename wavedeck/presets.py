"""EQ presets and the .EQF preset-library file format (read/write for interoperability)."""
import os

# name: (preamp, [10 band gains in dB])  - values chosen for this project
BUILTIN = {
    'Flat': (0, [0, 0, 0, 0, 0, 0, 0, 0, 0, 0]),
    'Bass Boost': (-3, [7, 6, 4, 2, 0, 0, 0, 0, 0, 0]),
    'Bass & Treble': (-3, [6, 5, 2, 0, -2, 0, 2, 5, 6, 6]),
    'Treble Boost': (-3, [0, 0, 0, 0, 0, 1, 3, 5, 6, 7]),
    'Vocal': (0, [-3, -2, 0, 3, 5, 4, 2, 0, -1, -2]),
    'Rock': (-1, [5, 3, -2, -4, -1, 2, 5, 6, 6, 6]),
    'Pop': (0, [-1, 2, 4, 5, 3, 0, -1, -1, -1, -1]),
    'Jazz': (0, [3, 2, 1, 2, -1, -1, 0, 1, 2, 3]),
    'Classical': (0, [0, 0, 0, 0, 0, 0, -3, -4, -4, -5]),
    'Electronic': (-2, [6, 5, 1, 0, -2, 2, 1, 2, 5, 6]),
    'Loudness': (-4, [6, 4, 0, 0, -1, 0, -1, -4, 5, 2]),
    'Soft': (0, [3, 1, 0, -1, 0, 3, 6, 7, 8, 9]),
    'Headphones': (-2, [4, 6, 3, -2, -1, 2, 4, 6, 7, 8]),
    'Small Speakers': (-3, [8, 7, 5, 2, 0, -1, -2, 0, 1, 1]),
    'Live': (0, [-3, 0, 2, 3, 3, 3, 2, 2, 2, 2]),
    'Large Hall': (0, [7, 7, 4, 4, 0, -3, -3, -3, 0, 0]),
}

EQF_HEADER = b'Winamp EQ library file v1.1\x1a!--'
_NAME_LEN = 257


def _db_to_byte(db):
    db = max(-12.0, min(12.0, float(db)))
    return int(round((12.0 - db) * 63.0 / 24.0))


def _byte_to_db(b):
    db = round(12.0 - min(63, max(0, b)) * 24.0 / 63.0, 1)
    return 0.0 if abs(db) < 0.3 else db


def read_eqf(path):
    """Return a list of (name, preamp, gains)."""
    with open(path, 'rb') as f:
        data = f.read()
    if not data.startswith(EQF_HEADER[:27]):
        raise ValueError('Not an EQF preset file')
    off = len(EQF_HEADER)
    out = []
    rec = _NAME_LEN + 11
    while off + rec <= len(data):
        name = data[off:off + _NAME_LEN].split(b'\0', 1)[0].decode('latin-1', 'replace') or 'Preset'
        vals = data[off + _NAME_LEN: off + rec]
        gains = [_byte_to_db(v) for v in vals[:10]]
        out.append((name, _byte_to_db(vals[10]), gains))
        off += rec
    if not out:
        raise ValueError('EQF file contains no presets')
    return out


def write_eqf(path, presets):
    """presets: list of (name, preamp, gains)."""
    buf = bytearray(EQF_HEADER)
    for name, pre, gains in presets:
        nb = name.encode('latin-1', 'replace')[:_NAME_LEN - 1]
        buf += nb + b'\0' * (_NAME_LEN - len(nb))
        buf += bytes(_db_to_byte(g) for g in gains[:10]) + bytes([_db_to_byte(pre)])
    tmp = path + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(buf)
    os.replace(tmp, path)
