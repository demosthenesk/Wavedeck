#!/usr/bin/env python3
"""Acceptance batch for libmilkdrop3: loads + renders every preset in a list, in parallel
worker processes (a crashing preset only costs its worker a restart), and summarises the
results: % of presets whose shaders all compiled and rendered, and the top failure reasons.

usage: batch_run.py LIST OUT_PREFIX [--procs 6] [--size 320x180] [--frames 3] [--tex DIR]...
writes OUT_PREFIX.results.txt (raw lines), OUT_PREFIX.summary.txt
"""
import argparse, collections, os, queue, re, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.path.join(HERE, '..', 'build', 'md3_render_test')


def run_chunk(paths, args, out_lines, lock, progress):
    """Runs one worker over 'paths'.  A crash restarts the worker after the crashing preset; a
    preset that keeps the worker silent for --watchdog seconds (runaway code, endless compile) is
    killed, recorded as a timeout ("T") and skipped."""
    i = 0
    while i < len(paths):
        lst = '/tmp/md3_batch_%d_%d.txt' % (os.getpid(), threading.get_ident())
        with open(lst, 'w') as f:
            f.write('\n'.join(paths[i:]) + '\n')
        w, h = args.size.split('x')
        cmd = [BIN, '-batch', lst, '-bframes', str(args.frames), '-w', w, '-h', h, '-nocache']
        for t in args.tex:
            cmd += ['-tex', t]
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors='replace')
        q = queue.Queue()

        def reader():
            for line in p.stdout:
                q.put(line)
            q.put(None)
        threading.Thread(target=reader, daemon=True).start()
        done_here = 0
        timed_out = False
        last = time.time()
        while True:
            try:
                line = q.get(timeout=1.0)
            except queue.Empty:
                if time.time() - last > args.watchdog:
                    timed_out = True
                    p.kill()
                    # drain what is left
                    while q.get() is not None:
                        pass
                    break
                continue
            if line is None:
                break
            last = time.time()
            line = line.rstrip('\n')
            if line.startswith('R '):
                done_here += 1
                with lock:
                    out_lines.append(line)
                    progress[0] += 1
            elif line.startswith('E ') or line.startswith('L ') or line.startswith('W ') or line.startswith('D '):
                with lock:
                    out_lines.append(line)
        p.wait()
        i += done_here
        if i < len(paths) and (timed_out or p.returncode != 0):
            # the preset after the last reported one hung / crashed the worker
            with lock:
                out_lines.append('%s %d %s' % ('T' if timed_out else 'C', p.returncode, paths[i]))
                progress[0] += 1
            i += 1
        elif i < len(paths) and done_here == 0:
            break
        try:
            os.unlink(lst)
        except OSError:
            pass


def category(err):
    e = re.sub(r'^preset "[^"]*": ', '', err)
    e = re.sub(r"ERROR: (0:)?\d+:\s*", '', e)
    e = re.sub(r'0:\d+\(\d+\): ', '', e)
    e = re.sub(r"'[^']*'", "'X'", e)
    e = re.sub(r'"[^"]*"', '"X"', e)
    e = re.sub(r'\b\d+\b', 'N', e)
    return e[:140]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('list')
    ap.add_argument('out')
    ap.add_argument('--procs', type=int, default=6)
    ap.add_argument('--size', default='320x180')
    ap.add_argument('--frames', type=int, default=3)
    ap.add_argument('--tex', action='append', default=[])
    ap.add_argument('--watchdog', type=float, default=45.0, help='seconds without progress before a worker is killed')
    ap.add_argument('--bin', default=BIN)
    args = ap.parse_args()
    globals()['BIN'] = args.bin
    paths = [l.rstrip('\n') for l in open(args.list, encoding='utf-8', errors='surrogateescape') if l.strip()]
    chunks = [paths[k::args.procs] for k in range(args.procs)]
    lines, lock, progress = [], threading.Lock(), [0]
    t0 = time.time()
    th = [threading.Thread(target=run_chunk, args=(c, args, lines, lock, progress)) for c in chunks]
    for t in th:
        t.start()
    while any(t.is_alive() for t in th):
        time.sleep(10)
        print('  %d / %d  (%.0f s)' % (progress[0], len(paths), time.time() - t0), flush=True)
    for t in th:
        t.join()
    wall = time.time() - t0
    with open(args.out + '.results.txt', 'w', encoding='utf-8', errors='surrogateescape') as f:
        f.write('\n'.join(lines) + '\n')

    # ---- summary
    res = {}
    errs = collections.defaultdict(list)
    crashes = []
    timeouts = []
    logs = {}
    load_ms = []
    worst = []
    doubles = {}
    for l in lines:
        if l.startswith('R '):
            parts = l.split(' ', 5)
            st, gl, ms1 = int(parts[1]), int(parts[2]), float(parts[3])
            res[parts[5]] = (st, gl)
            load_ms.append(ms1)
        elif l.startswith('E '):
            p, _, e = l[2:].partition('\t')
            errs[p].append(e)
        elif l.startswith('L '):
            p, _, e = l[2:].partition('\t')
            logs[p] = e
        elif l.startswith('W '):
            worst.append(float(l.split(' ', 2)[1]))
        elif l.startswith('D '):
            doubles[l] = 1
        elif l.startswith('C '):
            crashes.append(l.split(' ', 2)[2])
        elif l.startswith('T '):
            timeouts.append(l.split(' ', 2)[2])
    total = len(paths)
    shader_presets = [p for p, (st, gl) in res.items() if st & 5]
    # (in a double preset, an error of preset 1 only shows in the E lines)
    def comp_err(p):
        return any('error compiling' in e for e in errs.get(p, []))
    ok_shader = [p for p in shader_presets if not (res[p][0] & (2 | 8 | 0x100)) and res[p][1] == 0 and not comp_err(p)]
    all_ok = [p for p, (st, gl) in res.items() if not (st & (2 | 8 | 0x100)) and gl == 0 and not comp_err(p)]
    cats = collections.Counter()
    example = {}
    for p in shader_presets:
        if p in ok_shader:
            continue
        st, gl = res[p]
        reasons = ([logs[p]] if p in logs else []) or [e for e in errs.get(p, []) if 'error compiling' in e] or [e for e in errs.get(p, []) if 'shader' in e] or \
            (['GL error 0x%x' % gl] if gl else ['(no message)'])
        c = category(reasons[0])
        cats[c] += 1
        example.setdefault(c, p)
    tex_missing = collections.Counter()
    for p, es in errs.items():
        for e in es:
            if 'could not find texture' in e or 'could not decode texture' in e:
                m = re.search(r"texture '([^']*)'", e)
                tex_missing[m.group(1) if m else e] += 1
    load_ms.sort()
    med = load_ms[len(load_ms) // 2] if load_ms else 0
    p95 = load_ms[int(len(load_ms) * 0.95)] if load_ms else 0
    out = []
    out.append('list: %s' % args.list)
    out.append('presets: %d, processed: %d, crashes: %d, watchdog timeouts (> %.0f s): %d, wall %.0f s' % (
        total, len(res) + len(crashes) + len(timeouts), len(crashes), args.watchdog, len(timeouts), wall))
    out.append('presets with pixel shaders: %d' % len(shader_presets))
    if shader_presets:
        out.append('  all shaders compiled + rendered (no fallback, no GL error): %d = %.2f%%' %
                   (len(ok_shader), 100.0 * len(ok_shader) / len(shader_presets)))
    out.append('all presets rendered without fallback or GL error: %d = %.2f%%' % (len(all_ok), 100.0 * len(all_ok) / max(1, total)))
    out.append('time until the new preset is shown (prepared in the background, uncached): median %.1f ms, 95%% %.1f ms' % (med, p95))
    if worst:
        worst.sort()
        out.append('longest frame while a preset was being prepared: median %.1f ms, 95%% %.1f ms, max %.1f ms, frames > 33 ms: %d of %d presets' % (
            worst[len(worst) // 2], worst[int(len(worst) * 0.95)], worst[-1], sum(1 for w in worst if w > 33.3), len(worst)))
    if doubles:
        out.append('double presets recognised (both presets loaded, pattern applied): %d' % len(doubles))
    out.append('top failure categories (shader presets):')
    for c, n in cats.most_common(30):
        out.append('  %6d  %s\n          e.g. %s' % (n, c, example[c]))
    out.append('missing / undecodable textures (top 15 of %d names):' % len(tex_missing))
    for t, n in tex_missing.most_common(15):
        out.append('  %6d  %s' % (n, t))
    if crashes:
        out.append('crashes:')
        for c in crashes[:50]:
            out.append('  ' + c)
    if timeouts:
        out.append('watchdog timeouts:')
        for c in timeouts[:50]:
            out.append('  ' + c)
    txt = '\n'.join(out)
    with open(args.out + '.summary.txt', 'w') as f:
        f.write(txt + '\n')
    print(txt)


if __name__ == '__main__':
    main()
