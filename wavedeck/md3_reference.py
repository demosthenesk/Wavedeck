"""Names and quick reference for the MilkDrop 3 preset editor: syntax colouring, Ctrl+Space
completion and the F9 panel.  The lists follow the MilkDrop 2 preset authoring guide (BSD
MilkDrop sources) and the MilkDrop 3 manual; the text is our own."""
import os

EEL_FUNCS = ['abs', 'acos', 'asin', 'atan', 'atan2', 'band', 'bor', 'bnot', 'ceil', 'cos', 'exec2', 'exec3',
             'exp', 'floor', 'freembuf', 'invsqrt', 'log', 'log10', 'max', 'min', 'mem_get_values',
             'mem_insert_shuffle', 'mem_multiply_sum', 'mem_set_values', 'memcpy', 'memset', 'rand', 'sigmoid',
             'sign', 'sin', 'sqr', 'sqrt', 'stack_exch', 'stack_peek', 'stack_pop', 'stack_push', 'tan', 'if',
             'loop', 'while', 'above', 'below', 'equal', 'pow', 'int', 'megabuf', 'gmegabuf', 'assign']

AUDIO = ['bass', 'mid', 'treb', 'bass_att', 'mid_att', 'treb_att', 'vol', 'vol_att']
COMMON_RO = ['time', 'fps', 'frame', 'progress'] + AUDIO[:6] + ['meshx', 'meshy', 'pixelsx', 'pixelsy',
                                                             'aspectx', 'aspecty']
MD3_EXTRA = ['beat_pulse', 'beat_phase', 'beat_bpm', 'beat_conf', 'beat_count', 'bar_phase',
             'onset', 'onset_kick', 'onset_snare', 'onset_hat'] + \
    ['band%d' % i for i in range(1, 9)] + ['band%d_att' % i for i in range(1, 9)] + \
    ['voice', 'voice_att', 'daw_play', 'daw_bpm', 'daw_pos', 'daw_time', 'daw_bar', 'daw_sig_num', 'daw_sig_den',
     'mouse.x', 'mouse.y', 'mouse.z', 'webcam_on', 'webcam_new', 'webcam_motion', 'webcam_motion_x',
     'webcam_motion_y']
Q_VARS = ['q%d' % i for i in range(1, 65)]
T_VARS = ['t%d' % i for i in range(1, 17)]
MOTION = ['zoom', 'zoomexp', 'rot', 'warp', 'cx', 'cy', 'dx', 'dy', 'sx', 'sy']
PER_FRAME = MOTION + ['wave_mode', 'wave_x', 'wave_y', 'wave_r', 'wave_g', 'wave_b', 'wave_a', 'wave_mystery',
                      'wave_usedots', 'wave_thick', 'wave_additive', 'wave_brighten', 'wave_thickness',
                      'ob_size', 'ob_r', 'ob_g', 'ob_b', 'ob_a', 'ib_size', 'ib_r', 'ib_g', 'ib_b', 'ib_a',
                      'mv_x', 'mv_y', 'mv_dx', 'mv_dy', 'mv_l', 'mv_r', 'mv_g', 'mv_b', 'mv_a',
                      'decay', 'gamma', 'echo_zoom', 'echo_alpha', 'echo_orient', 'darken_center', 'wrap',
                      'invert', 'brighten', 'darken', 'solarize', 'monitor', 'b1n', 'b2n', 'b3n', 'b1x', 'b2x',
                      'b3x', 'b1ed', 'cam3d', 'cam_x', 'cam_y', 'cam_z', 'cam_yaw', 'cam_pitch', 'cam_roll',
                      'cam_dist']
PER_VERTEX = ['x', 'y', 'rad', 'ang'] + MOTION
WAVE_FRAME = ['r', 'g', 'b', 'a', 'samples', 'thickness']
WAVE_POINT = ['sample', 'value1', 'value2', 'x', 'y', 'z', 'r', 'g', 'b', 'a', 'thickness']
SHAPE_FRAME = ['x', 'y', 'z', 'rad', 'ang', 'ang_x', 'ang_y', 'tex_ang', 'tex_zoom', 'sides', 'textured', 'instance',
               'num_inst', 'additive', 'thick', 'r', 'g', 'b', 'a', 'r2', 'g2', 'b2', 'a2', 'border_r',
               'border_g', 'border_b', 'border_a']

HLSL_TYPES = ['float', 'float2', 'float3', 'float4', 'float2x2', 'float3x3', 'float4x4', 'half', 'half2',
              'half3', 'half4', 'int', 'int2', 'int3', 'int4', 'bool', 'void', 'sampler', 'sampler2D', 'sampler3D',
              'texture', 'vec2', 'vec3', 'vec4', 'mat2', 'mat3', 'mat4', 'ivec2', 'ivec3', 'ivec4']
HLSL_KEYWORDS = ['if', 'else', 'for', 'while', 'do', 'return', 'break', 'continue', 'static', 'const',
                 'uniform', 'in', 'out', 'inout', 'struct', 'shader_body', 'discard', 'true', 'false']
HLSL_FUNCS = ['tex2D', 'tex3D', 'tex2Dlod', 'tex2Dbias', 'texture', 'texelFetch', 'textureLod', 'lerp', 'mix',
              'saturate', 'frac', 'fract', 'fmod', 'mod', 'dot', 'cross', 'normalize', 'length', 'distance',
              'clamp', 'min', 'max', 'abs', 'sin', 'cos', 'tan', 'asin', 'acos', 'atan', 'atan2', 'sinh', 'cosh',
              'tanh', 'pow', 'exp', 'exp2', 'log', 'log2', 'log10', 'sqrt', 'rsqrt', 'floor', 'ceil', 'round',
              'trunc', 'sign', 'smoothstep', 'step', 'mul', 'reflect', 'refract', 'ddx', 'ddy', 'fwidth', 'any',
              'all', 'degrees', 'radians', 'determinant', 'transpose', 'GetPixel', 'GetBlur1', 'GetBlur2',
              'GetBlur3', 'lum', 'get_fft', 'get_fft_hz', 'get_fft_peak', 'get_fft_peak_hz', 'get_wave',
              'get_wave_left', 'get_wave_right', 'mainImage']
HLSL_VARS = ['uv', 'uv_orig', 'rad', 'ang', 'ret', 'ret_a', 'hue_shader', 'time', 'fps', 'frame', 'progress',
             'bass', 'mid', 'treb', 'vol', 'bass_att', 'mid_att', 'treb_att', 'vol_att', 'aspect', 'texsize',
             'roam_cos', 'roam_sin', 'slow_roam_cos', 'slow_roam_sin', 'mip_x', 'mip_y', 'mip_xy', 'mip_avg',
             'blur1_min', 'blur1_max', 'blur2_min', 'blur2_max', 'blur3_min', 'blur3_max', 'rand_frame',
             'rand_preset'] + ['rot_%s%d' % (k, i) for k in ('s', 'd', 'f', 'vf', 'uf', 'rand') for i in range(1, 5)] + \
    Q_VARS + MD3_EXTRA[:28] + ['mouse', 'iResolution', 'iTime', 'iTimeDelta', 'iFrame', 'iMouse', 'iChannel0',
                               'iChannel1', 'iChannel2', 'iChannel3', 'iChannelResolution', 'fragCoord',
                               'fragColor']
SAMPLERS = ['sampler_main', 'sampler_fc_main', 'sampler_pc_main', 'sampler_fw_main', 'sampler_pw_main',
            'sampler_blur1', 'sampler_blur2', 'sampler_blur3', 'sampler_noise_lq', 'sampler_noise_lq_lite',
            'sampler_noise_mq', 'sampler_noise_hq', 'sampler_noisevol_lq', 'sampler_noisevol_hq',
            'sampler_fft', 'sampler_wave', 'sampler_webcam', 'sampler_bufA', 'sampler_bufB', 'sampler_bufC',
            'sampler_bufD', 'sampler_fc_bufA', 'sampler_fc_bufB', 'sampler_fc_bufC', 'sampler_fc_bufD',
            'texsize_noise_lq', 'texsize_noise_mq', 'texsize_noise_hq', 'texsize_noisevol_lq',
            'texsize_noisevol_hq']


def eel_names(section):
    """Variables for a code section id (md3_presetdoc section ids)."""
    if section.startswith('wave'):
        base = COMMON_RO + Q_VARS + T_VARS + WAVE_FRAME
        if section.endswith('per_point'):
            base += WAVE_POINT
    elif section.startswith('shape'):
        base = COMMON_RO + Q_VARS + T_VARS + SHAPE_FRAME
    elif section == 'per_vertex':
        base = COMMON_RO + Q_VARS + PER_VERTEX
    else:
        base = COMMON_RO + Q_VARS + PER_FRAME
    return sorted(set(base + MD3_EXTRA))


def completions(section, lang):
    """(name, kind) candidates for Ctrl+Space."""
    if lang == 'eel':
        return [(n, 'var') for n in eel_names(section)] + [(f + '(', 'function') for f in EEL_FUNCS]
    out = [(n, 'var') for n in HLSL_VARS + SAMPLERS] + [(f + '(', 'function') for f in HLSL_FUNCS]
    out += [(t, 'type') for t in HLSL_TYPES] + [(k, 'keyword') for k in HLSL_KEYWORDS]
    return out


def quick_reference(section, lang):
    """The F9 panel text for the current section."""
    if lang == 'eel':
        if section.startswith('wave'):
            where = 'custom wave ' + ('per-point' if section.endswith('per_point') else
                                      'per-frame' if 'per_frame' in section else 'init')
            own = WAVE_FRAME + (WAVE_POINT if section.endswith('per_point') else [])
        elif section.startswith('shape'):
            where = 'custom shape ' + ('per-frame' if 'per_frame' in section else 'init')
            own = SHAPE_FRAME
        elif section == 'per_vertex':
            where = 'per-vertex (runs on every point of the warp grid)'
            own = PER_VERTEX
        else:
            where = 'per-frame' if section == 'per_frame' else 'per-frame init (runs once)'
            own = PER_FRAME
        lines = [
            'EEL equations - %s' % where,
            '',
            'Syntax:  a = b*2 + c;   if(cond, x, y)   loop(n, expr)   while(expr)',
            '         x += 1;  x %= 4;  // comment   /* block */   megabuf[i] = v;',
            '         0 is false, anything else true.  above(a,b) below(a,b) equal(a,b)',
            '',
            'Values you set here:',
            '  ' + ', '.join(own),
            '',
            'Read-only values:',
            '  ' + ', '.join(COMMON_RO),
            '',
            'q1 ... q64 go from the per-frame code to the waves, shapes, per-vertex code and shaders.',
            't1 ... t16 go from a wave / shape per-frame code to its per-point code.',
            '',
            'MilkDrop 3 values (read-only):',
            '  beat_pulse beat_phase beat_bpm beat_conf beat_count bar_phase',
            '  onset onset_kick onset_snare onset_hat   band1..band8 (+_att)   voice voice_att',
            '  daw_play daw_bpm daw_pos daw_time daw_bar daw_sig_num daw_sig_den',
            '  mouse.x mouse.y mouse.z   webcam_on webcam_new webcam_motion(_x/_y)',
            '',
            '3D (per-frame): cam3d=1, cam_x/y/z, cam_yaw/pitch/roll, cam_dist; points and shapes get z.',
            '',
            'Functions:',
            '  ' + ', '.join(EEL_FUNCS),
            '',
            'Keys: Ctrl+Enter apply   Ctrl+Space complete   F9 this panel   Ctrl+S save',
        ]
        return '\n'.join(lines)
    lines = [
        'Shader (HLSL, or Shadertoy-style GLSL with mainImage)',
        '',
        'MilkDrop shader:      shader_body { ... ret = float3(r, g, b); }',
        '  uv (0..1, warped in the comp), uv_orig, rad, ang, ret (output), hue_shader (comp)',
        'Shadertoy style:      void mainImage(out vec4 fragColor, in vec2 fragCoord) { ... }',
        '  iResolution iTime iTimeDelta iFrame iMouse iChannel0..3 (0..3 = buffers A..D)',
        '  bottom-left origin, as on Shadertoy;  MilkDrop names keep working (md_ prefix also)',
        '',
        'Pictures:',
        '  sampler_main (last frame)  sampler_fc_main / pc / fw / pw (filtering, clamp/wrap)',
        '  GetPixel(uv)  GetBlur1(uv) GetBlur2(uv) GetBlur3(uv)  tex2D(sampler_xxx, uv)',
        '  sampler_noise_lq/mq/hq  sampler_noisevol_lq/hq  sampler_<texture file name>',
        '  sampler_bufA..D (this frame, if already drawn) / sampler_fc_bufA.. (last frame)',
        '  sampler_fft  sampler_wave  sampler_webcam (black: no webcam in Wavedeck)',
        '',
        'Values:',
        '  time fps frame progress  bass mid treb vol (+_att)  aspect texsize',
        '  q1..q64  rand_frame rand_preset  roam_cos/sin  slow_roam_cos/sin  rot_s1.. rot_rand4',
        '  blur1_min..blur3_max  mip_x mip_y mip_avg',
        '  beat_pulse beat_phase beat_bpm ... (MilkDrop 3 values, also in shaders)',
        '',
        'Sound:  get_fft(x) get_fft_hz(hz) get_fft_peak(x) get_wave(x) get_wave_left/right(x)',
        '',
        '.milk3 order of a frame: per-frame, per-vertex, buffers A-D, warp, waves/shapes, comp.',
        'Common code is put in front of every shader.  bufX_format=16/32, bufX_mipmap=1, bufX_scale=0.5',
        '',
        'Functions:',
        '  ' + ', '.join(HLSL_FUNCS),
        '',
        'Keys: Ctrl+Enter apply   Ctrl+Space complete   F9 this panel   Ctrl+S save',
    ]
    return '\n'.join(lines)


# ---------------------------------------------------------------- GtkSourceView language files
def _lang(id_, name, kw_groups, comments, strings=True):
    ctx = []
    defs = []
    for cid, style, words in kw_groups:
        defs.append('    <context id="%s" style-ref="%s">\n%s\n    </context>' % (
            cid, style, '\n'.join('      <keyword>%s</keyword>' % w.replace('.', '\\.') for w in sorted(set(words)))))
        ctx.append('        <context ref="%s"/>' % cid)
    com = []
    if 'line' in comments:
        com.append('''    <context id="line-comment" style-ref="comment" end-at-line-end="true">
      <start>//|\\\\\\\\</start>
    </context>''')
        ctx.insert(0, '        <context ref="line-comment"/>')
    if 'block' in comments:
        com.append('''    <context id="block-comment" style-ref="comment">
      <start>/\\*</start><end>\\*/</end>
    </context>''')
        ctx.insert(0, '        <context ref="block-comment"/>')
    if 'preproc' in comments:
        com.append('''    <context id="preproc" style-ref="preprocessor" end-at-line-end="true">
      <start>^\\s*#</start>
    </context>''')
        ctx.insert(0, '        <context ref="preproc"/>')
    num = '''    <context id="number" style-ref="number">
      <match extended="true">(?&lt;![\\w\\.])([0-9]+\\.?[0-9]*|\\.[0-9]+)([eE][+-]?[0-9]+)?[fF]?(?![\\w\\.])</match>
    </context>'''
    ctx.append('        <context ref="number"/>')
    return '''<?xml version="1.0" encoding="UTF-8"?>
<!-- generated by Wavedeck (md3_reference.py) -->
<language id="%s" name="%s" version="2.0" _section="Source">
  <styles>
    <style id="comment" name="Comment" map-to="def:comment"/>
    <style id="keyword" name="Keyword" map-to="def:keyword"/>
    <style id="type" name="Type" map-to="def:type"/>
    <style id="function" name="Function" map-to="def:function"/>
    <style id="variable" name="Variable" map-to="def:identifier"/>
    <style id="special" name="Special" map-to="def:special-constant"/>
    <style id="number" name="Number" map-to="def:number"/>
    <style id="preprocessor" name="Preprocessor" map-to="def:preprocessor"/>
  </styles>
  <definitions>
%s
%s
%s
    <context id="%s">
      <include>
%s
      </include>
    </context>
  </definitions>
</language>
''' % (id_, name, '\n'.join(com), num, '\n'.join(defs), id_, '\n'.join(ctx))


def write_language_files(folder):
    """Writes milkdrop-eel.lang and milkdrop-hlsl.lang into folder (GtkSourceView 4 search path)."""
    os.makedirs(folder, exist_ok=True)
    eel_vars = sorted(set(PER_FRAME + PER_VERTEX + COMMON_RO + WAVE_POINT + SHAPE_FRAME + WAVE_FRAME + AUDIO))
    eel = _lang('milkdrop-eel', 'MilkDrop EEL', [
        ('functions', 'function', EEL_FUNCS),
        ('qvars', 'special', Q_VARS + T_VARS + [n for n in MD3_EXTRA if '.' not in n]),
        ('vars', 'variable', eel_vars),
    ], ('line', 'block'))
    hlsl = _lang('milkdrop-hlsl', 'MilkDrop HLSL', [
        ('keywords', 'keyword', HLSL_KEYWORDS),
        ('types', 'type', HLSL_TYPES),
        ('functions', 'function', HLSL_FUNCS),
        ('samplers', 'special', SAMPLERS),
        ('vars', 'variable', [v for v in HLSL_VARS if '.' not in v]),
    ], ('line', 'block', 'preproc'))
    for fn, txt in (('milkdrop-eel.lang', eel), ('milkdrop-hlsl.lang', hlsl)):
        p = os.path.join(folder, fn)
        try:
            with open(p) as f:
                if f.read() == txt:
                    continue
        except OSError:
            pass
        with open(p, 'w') as f:
            f.write(txt)
    return folder
