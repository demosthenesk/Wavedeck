"""Persistent settings (~/.config/wavedeck/config.json)."""
import json
import os

from gi.repository import GLib

DIR = os.path.join(GLib.get_user_config_dir(), 'wavedeck')
FILE = os.path.join(DIR, 'config.json')
PLAYLIST = os.path.join(DIR, 'playlist.m3u8')

DEFAULTS = {
    'volume': 0.8, 'balance': 0.0, 'shuffle': False, 'repeat': False, 'manual_advance': False,
    'eq_enabled': True, 'eq_auto': False, 'eq_preamp': 0.0, 'eq_gains': [0.0] * 10,
    'show_eq': True, 'show_pl': True, 'pl_height': 232, 'scale': 1, 'zoom': 1.5, 'last_zoom': 1.5, 'always_on_top': False,
    'time_remaining': False, 'vis_mode': 'spectrum', 'theme': 'Graphite Amber', 'autoscroll': True,
    'shade': False, 'pos': None, 'bookmarks': [], 'user_presets': {}, 'auto_presets': {},
    'default_preset': None, 'last_dir': None, 'current_index': -1, 'resume_pos': 0.0,
    'resume': True, 'pl_numbers': True, 'fade_seconds': 2.0,
    'milkdrop_presets': '', 'milkdrop_textures': '', 'milkdrop_duration': 20, 'milkdrop_softcut': 3.0,
    'milkdrop_mesh': '64x48', 'milkdrop_fps': 60, 'milkdrop_random': True, 'milkdrop_hardcuts': False,
    'milkdrop_names': True, 'milkdrop_locked': False, 'milkdrop_last': '', 'milkdrop_size': [720, 450],
    'milkdrop_quality': 1.0,
    # MilkDrop 3 engine (experimental)
    'milkdrop3_presets': [], 'milkdrop3_textures': [], 'milkdrop3_duration': 20, 'milkdrop3_mesh': '48x36', 'milkdrop3_random': True,
    'milkdrop3_locked': False, 'milkdrop3_hardcuts': False, 'milkdrop3_skip_shader_presets': False, 'milkdrop3_last': '',
    'milkdrop3_size': [960, 540], 'milkdrop3_quality': 1.0,
    # MilkDrop 3 features (1.4.0)
    'milkdrop3_fps': 60, 'milkdrop3_blend': 2, 'milkdrop3_hardcut_mode': 0, 'milkdrop3_show_name': False,
    'milkdrop3_show_fps': False, 'milkdrop3_show_rating': False, 'milkdrop3_window_mode': 0,
    'milkdrop3_pattern_mode': -2, 'milkdrop3_direction': 2, 'milkdrop3_menubar': True, 'milkdrop3_sprite_dirs': [],
    'milkdrop3_list_filter': 3,
}


class Config(dict):
    def __init__(self):
        super().__init__(DEFAULTS)
        try:
            with open(FILE, encoding='utf-8') as f:
                data = json.load(f)
            if isinstance(data, dict):
                self.update({k: v for k, v in data.items() if k in DEFAULTS})
        except (OSError, ValueError):
            pass
        if not isinstance(self.get('eq_gains'), list) or len(self['eq_gains']) != 10:
            self['eq_gains'] = [0.0] * 10

    def save(self):
        os.makedirs(DIR, exist_ok=True)
        tmp = FILE + '.tmp'
        with open(tmp, 'w', encoding='utf-8') as f:
            json.dump(self, f, indent=1)
        os.replace(tmp, FILE)
