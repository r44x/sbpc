"""Deep test: plays every supported version of the game through the same scripted routes and compares
the result with the last accepted run. Standard library only. Needs your own discs; nothing it makes
may be committed (it all lands in recompiled/deep-test, which git ignores).

    python program/scripts/deep_test.py                 run everything, compare with the baseline
    python program/scripts/deep_test.py --accept        also make this run the new baseline
    python program/scripts/deep_test.py --only eur,jpn --scenarios battle,master
    python program/scripts/deep_test.py --stages all    also every Normal Game stage in 16:9 (warped to)

For each version found in the games folder (one disc each) it:
  1. copies the built programs (builds/ by default) to <out>/bin, so a running builds\\sbpc.exe is never
     locked, and builds the game into <out>/data/<version> with "--cli prepare" (a build is redone only
     when SBPC's code changed, so the build itself is tested too);
  2. runs each scenario headless ("--cli boot" with scripted pad input): the intro, Normal Game, Battle
     Game (also widescreen, and at 60 Hz for PAL), Master Game; screenshots every few seconds, the sound
     output and boot_report.txt;
  3. checks health (exit code, a picture that isn't blank at the end, sound that isn't silent, no "Features
     not drawn yet", no illegal sound-CPU instructions) and compares every
     screenshot and the sound with the baseline: emulation is deterministic, so any change shows up.

<out>/report.html shows the summary and, for each changed screenshot, baseline / now / the changed pixels.
Exit code: 0 all healthy (changes are listed for review), 1 a health check failed, 2 setup problem.
"""
import argparse
import concurrent.futures
import hashlib
import html
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
EXE = '.exe' if os.name == 'nt' else ''

# ---- pad input -----------------------------------------------------------------------------------------
START, A, UP, DOWN, LEFT, RIGHT = 0x0800, 0x0400, 0x1000, 0x2000, 0x4000, 0x8000


def presses(frames, mask, length):
    return [(f, f + length - 1, mask) for f in frames]


def play_pattern(first, last):
    """Walk around and drop bombs: a fixed 200-frame cycle, so every run is the same."""
    cycle = [(0, 29, LEFT), (32, 36, A), (40, 79, RIGHT), (84, 88, A), (92, 119, UP), (124, 128, A),
             (132, 169, DOWN), (174, 178, A)]
    out = []
    for base in range(first, last, 200):
        out += [(base + a, base + b, m) for a, b, m in cycle if base + b < last]
    return out


def route(family, mode):
    """Menu presses from power-on into a mode. West = USA/Europe, japan = Japan and its demo.
    USA/Europe: Start pulses reach the title menu (Normal, Battle, Master); Japan needs 8-frame presses."""
    if family == 'west':
        p = presses(range(600, 1081, 120), START, 5)
        downs = {'normal': 0, 'battle': 1, 'master': 2}[mode]
        p += presses([1150, 1200][:downs], DOWN, 5) + presses([1250], START, 5)
        p += presses(range(1700, 3501, 90), A, 5)
    else:
        p = presses(range(600, 1001, 100), START, 8)
        downs = {'normal': 0, 'battle': 1, 'master': 2}[mode]
        p += presses([1650, 1675][:downs], DOWN, 8) + presses([1700], START, 8)
        p += presses(range(2100, 3901, 90), A, 8)
    return p


def extras_picks(family):
    """Without the import: Left presses on the character select; from White Bomber the cursor wraps to the right
    end (Mecha, then Yuna, Manto), so the battle has them."""
    if family == 'west':
        return presses([2650, 2670, 2700], LEFT, 5)
    return presses([3050, 3070], LEFT, 8)


def imported_route(family):
    """The Battle route with the import: the cursor walks the pedestals left to right (0-5, Ziria, 6-11, Pretty
    Bomber, Mecha). Player 1 presses Right 6 times from White Bomber to Ziria and picks; player 2's cursor starts
    on the next free one (Bonk) and presses Right 6 times to Pretty Bomber. The route's A presses wait meanwhile."""
    if family == 'west':
        first, step, hold, a1, a2, resume = 2650, 15, 5, 2770, 2930, 3000
    else:
        first, step, hold, a1, a2, resume = 3050, 20, 8, 3190, 3390, 3450
    p = [e for e in route(family, 'battle') if not first <= e[0] < resume]
    p += presses(range(first, first + 6 * step, step), RIGHT, hold) + presses([a1], A, hold)
    p += presses(range(a1 + 40, a1 + 40 + 6 * step, step), RIGHT, hold) + presses([a2], A, hold)
    return p


def input_string(events):
    return ','.join('%d-%d:%04X' % (a, b, m) for a, b, m in sorted(events))


# ---- stage warp --------------------------------------------------------------------------------------------
# The Normal Game keeps the world and the stage (both from 0) in two bytes of high work RAM; written while the
# route goes through the menus, the game starts at that stage (found by comparing RAM between stages 1-1 and 1-2
# and the world 2 cheat; the address is in the code's literal pools next to address + 1). The Japanese demo
# has no warp.
STAGE_ADDR = {'usa': 0x060C029C, 'eur': 0x060BFDFC, 'jpn': 0x060C0FEC}
# stages per world, the bosses last (world 5 ends with two)
STAGES = {1: 7, 2: 9, 3: 9, 4: 10, 5: 10}
# warped to in every run: one stage per world (1-6: its arena crosses the 4:3 edge), and 3-9 (the world 3 boss:
# its desert floor is drawn with NBG1 line scroll)
DEFAULT_WARPS = [(1, 6), (2, 1), (3, 1), (3, 9), (4, 1), (5, 1)]
WARPS = list(DEFAULT_WARPS)


def warp_poke(ver, world, stage, last):
    a = STAGE_ADDR[ver]
    first = 1300 if FAMILY[ver] == 'west' else 1700
    return ','.join('%d:%08X=%X,%d:%08X=%X' % (f, a, world - 1, f, a + 1, stage - 1) for f in range(first, last, 25))


# The Saturn clock every run starts from: 2026-11-27 12:00 UTC.
RTC = '1795780800'


# ---- scenarios -------------------------------------------------------------------------------------------
# name: (frames, screenshot every, first screenshot, builder(family) -> events, extra env, versions or None)
def scenarios():
    s = {
        'intro': (1500, 150, 150, lambda fam: [], {}, None),
        'normal': (9000, 300, 1200, lambda fam: route(fam, 'normal') + play_pattern(4000, 9000), {}, None),
        'battle': (8000, 300, 1200, lambda fam: route(fam, 'battle') + play_pattern(4200, 8000), {}, None),
        'battle-wide': (5400, 600, 3000, lambda fam: route(fam, 'battle') + play_pattern(4200, 5400),
                        {'SBPC_WIDE': '53'}, None),
        'master': (8000, 300, 1200, lambda fam: route(fam, 'master') + play_pattern(4200, 8000), {}, None),
        # 16:9 on the other modes too: the title, Normal Game and Master Game sides (mirrored picture edges)
        'normal-wide': (5400, 600, 1200, lambda fam: route(fam, 'normal') + play_pattern(4000, 5400),
                        {'SBPC_WIDE': '53'}, None),
        'master-wide': (5400, 600, 1200, lambda fam: route(fam, 'master') + play_pattern(4200, 5400),
                        {'SBPC_WIDE': '53'}, None),
        # PAL discs at 60 Hz, the game window's default for them (Video -> Frame rate)
        'battle-60hz': (8000, 300, 1200, lambda fam: route(fam, 'battle') + play_pattern(4200, 8000),
                        {'SBPC_60HZ': '1'}, ['eur']),
        'normal-60hz': (9000, 300, 1200, lambda fam: route(fam, 'normal') + play_pattern(4000, 9000),
                        {'SBPC_60HZ': '1'}, ['eur']),
        # the extra characters (imported from Flash SegaSaturn - Ochikazuki-hen when it's in the games folder):
        # player 1 moves right to Ziria, the next player to Pretty Bomber; only this scenario has them
        'battle-extras': (5400, 300, 2400, lambda fam: imported_route(fam) + play_pattern(4200, 5400),
                          {'EXTRAS': '1'}, ['usa', 'eur', 'jpn', 'jdemo']),
        # the extra characters switched on without the import: Manto, Yuna and Mecha join the 10 (13 pedestals);
        # the same Left presses pick Mecha, Yuna and Manto
        'battle-mecha': (5400, 300, 2400, lambda fam: route(fam, 'battle') + extras_picks(fam) + play_pattern(4200, 5400),
                         {'SBPC_EXTRAS_ON': '1'}, ['usa', 'eur', 'jpn', 'jdemo']),
    }
    # a stage of the Normal Game in 16:9, warped to; the stage start and some seconds of it
    for w, st in WARPS:
        s['stage-%d-%d' % (w, st)] = (3900, 300, 3300, lambda fam: route(fam, 'normal'),
                                      {'SBPC_WIDE': '53', 'WARP': (w, st)}, list(STAGE_ADDR))
    return s


FAMILY = {'usa': 'west', 'eur': 'west', 'jpn': 'japan', 'jdemo': 'japan'}
ORDER = ['usa', 'eur', 'jpn', 'jdemo']


# ---- PNG (8-bit RGB/RGBA, as SBPC writes them) ------------------------------------------------------------
def png_read(path):
    d = open(path, 'rb').read()
    i, idat = 8, b''
    w = h = ct = 0
    while i < len(d):
        n = struct.unpack('>I', d[i:i + 4])[0]
        t, c = d[i + 4:i + 8], d[i + 8:i + 8 + n]
        if t == b'IHDR':
            w, h, _, ct = struct.unpack('>IIBB', c[:10])
        elif t == b'IDAT':
            idat += c
        i += 12 + n
    bpp = 4 if ct == 6 else 3
    raw = zlib.decompress(idat)
    st = w * bpp
    prev = bytearray(st)
    rows, o = [], 0
    for _ in range(h):
        f = raw[o]
        line = bytearray(raw[o + 1:o + 1 + st])
        o += 1 + st
        if f == 1:
            for x in range(bpp, st):
                line[x] = (line[x] + line[x - bpp]) & 255
        elif f == 2:
            for x in range(st):
                line[x] = (line[x] + prev[x]) & 255
        elif f == 3:
            for x in range(st):
                line[x] = (line[x] + ((line[x - bpp] if x >= bpp else 0) + prev[x]) // 2) & 255
        elif f == 4:
            for x in range(st):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                c = prev[x - bpp] if x >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line) if bpp == 3 else bytes(v for k, v in enumerate(line) if k % 4 < 3))
        prev = line
    return w, h, rows


def png_write(path, w, h, rows):
    def chunk(t, c):
        return struct.pack('>I', len(c)) + t + c + struct.pack('>I', zlib.crc32(t + c) & 0xFFFFFFFF)
    data = b''.join(b'\0' + r for r in rows)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(data, 6)) + chunk(b'IEND', b''))


def colours(path):
    w, h, rows = png_read(path)
    return len({r[x:x + 3] for r in rows[::4] for x in range(0, w * 3, 12)})


def diff_image(a, b, out):
    """Changed pixels in red over a dimmed copy of the new picture; returns the count."""
    wa, ha, ra = png_read(a)
    wb, hb, rb = png_read(b)
    if (wa, ha) != (wb, hb):
        return -1
    rows, n = [], 0
    for y in range(hb):
        r = bytearray(rb[y])
        for x in range(0, wb * 3, 3):
            if ra[y][x:x + 3] != rb[y][x:x + 3]:
                r[x:x + 3] = b'\xff\x00\x00'
                n += 1
            else:
                r[x:x + 3] = bytes(v // 3 for v in r[x:x + 3])
        rows.append(bytes(r))
    png_write(out, wb, hb, rows)
    return n


# ---- running ----------------------------------------------------------------------------------------------
def run(cmd, env=None, timeout=1800):
    e = dict(os.environ)
    for k in list(e):
        if k.startswith('SBPC_') or k == 'RECOMPLAUNCHER_DATA':
            del e[k]   # only what the scenario sets
    e.update(env or {})
    p = subprocess.run(cmd, env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    return p.returncode, p.stdout.decode('utf-8', 'replace')


def find_extras_disc(cli, games):
    for dirpath, _, names in os.walk(games):
        for n in sorted(names):
            if n.lower().endswith(('.chd', '.cue')) and 'flash' in n.lower():
                path = os.path.join(dirpath, n)
                rc, out = run([cli, '--portable', '--cli', 'identify', path], timeout=300)
                if 'status : extras' in out:
                    return path
    return None


def find_discs(cli, games):
    found = {}
    for dirpath, _, names in os.walk(games):
        for n in sorted(names):
            if not n.lower().endswith(('.chd', '.cue')):
                continue
            path = os.path.join(dirpath, n)
            rc, out = run([cli, '--portable', '--cli', 'identify', path], timeout=120)
            m = re.search(r'status : supported.*?game\s*:.*\[(\w+)\]', out, re.S)
            if rc == 0 and m and m.group(1) not in found:
                found[m.group(1)] = path
    return found


def report_metrics(path):
    t = open(path, encoding='utf-8', errors='replace').read() if os.path.isfile(path) else ''
    m = {}
    f = re.search(r'Features not drawn yet, as enabled by the game:(.*?)\n\n', t, re.S)
    m['features'] = sorted(re.findall(r'\n  (.+?)\s+first at frame', f.group(1))) if f else ['(no report)']
    for key, pat in (('interpreted', r'Interpreted instructions: (\d+)'), ('mismatches', r'code-check mismatches: (\d+)'),
                     ('illegal', r'Sound CPU: .*illegal (\d+)')):
        x = re.search(pat, t)
        m[key] = int(x.group(1)) if x else -1
    u = re.search(r'pitch LFO (\d+), amp LFO (\d+), FM (\d+)', t)
    m['lfo_fm'] = [int(v) for v in u.groups()] if u else []
    return m


def audio_stats(path):
    d = open(path, 'rb').read() if os.path.isfile(path) else b''
    n = len(d) // 2
    peak, sq, step = 0, 0, max(1, n // 200000)
    vals = struct.unpack('<%dh' % n, d[:n * 2]) if n else ()
    for v in vals[::step]:
        peak = max(peak, abs(v))
        sq += v * v
    rms = (sq / max(1, len(vals[::step]))) ** 0.5
    return {'seconds': round(n / 2 / 44100, 1), 'peak': peak, 'rms': round(rms, 1),
            'sha1': hashlib.sha1(d).hexdigest()}


def run_version(ver, disc, args, out):
    bin_dir = os.path.join(out, 'bin')
    cli = os.path.join(bin_dir, ('sbpc-cli' if os.name == 'nt' else 'sbpc') + EXE)
    data = os.path.join(out, 'data', ver)
    res = {'version': ver, 'disc': os.path.basename(disc), 'scenarios': {}, 'build': ''}
    t0 = time.time()
    rc, txt = run([cli, '--data', data, '--cli', 'prepare', '--game=' + disc])
    res['build'] = ('ok' if rc == 0 else 'FAILED') + ' (%.0f s): %s' % (time.time() - t0, txt.strip().splitlines()[-1] if txt.strip() else '')
    if rc != 0:
        res['build_failed'] = txt[-2000:]
        return res
    if getattr(args, 'extras_disc', None):
        rc, txt = run([cli, '--data', data, '--cli', 'import-extras', args.extras_disc], timeout=600)
        res['build'] += '; extras: ' + (txt.strip().splitlines()[-1] if txt.strip() else 'rc %d' % rc)
    for name, (frames, every, first, build, env, only) in scenarios().items():
        if only and ver not in only:
            continue
        if 'EXTRAS' in env and not getattr(args, 'extras_disc', None):
            continue
        if args.scenarios and name not in args.scenarios:
            continue
        run_dir = os.path.join(out, 'runs', ver, name)
        shutil.rmtree(run_dir, ignore_errors=True)
        os.makedirs(run_dir)
        logs = os.path.join(data, 'logs')
        for f in os.listdir(logs) if os.path.isdir(logs) else []:
            if f.startswith('frame_') and f.endswith('.png'):
                os.remove(os.path.join(logs, f))
        e = dict(env)
        warp = e.pop('WARP', None)
        if warp:
            e['SBPC_POKE'] = warp_poke(ver, warp[0], warp[1], frames)
        if e.pop('EXTRAS', None) is None:
            e['SBPC_NO_EXTRAS'] = '1'   # imported extras stay out of every other scenario
        e['SBPC_RTC'] = RTC   # the game reads the clock (Normal Game's starting hearts depend on it)
        e['SBPC_INPUT'] = input_string(build(FAMILY[ver]))
        e['SBPC_SHOT_FROM'] = str(first)
        e['SBPC_WAV'] = os.path.join(run_dir, 'sound.raw')
        t0 = time.time()
        rc, txt = run([cli, '--data', data, '--cli', 'boot', disc, str(frames), '--screenshot-every=%d' % every], e)
        sc = {'exit': rc, 'seconds': round(time.time() - t0, 1), 'shots': []}
        for f in sorted(os.listdir(logs)):
            if f.startswith('frame_') and f.endswith('.png'):
                shutil.move(os.path.join(logs, f), os.path.join(run_dir, f))
                sc['shots'].append(f)
        if os.path.isfile(os.path.join(logs, 'boot_report.txt')):
            shutil.copy(os.path.join(logs, 'boot_report.txt'), run_dir)
        open(os.path.join(run_dir, 'output.txt'), 'w', encoding='utf-8').write(txt)
        sc['metrics'] = report_metrics(os.path.join(run_dir, 'boot_report.txt'))
        sc['audio'] = audio_stats(e['SBPC_WAV'])
        os.remove(e['SBPC_WAV'])   # large; its hash and levels are kept
        sc['last_colours'] = colours(os.path.join(run_dir, sc['shots'][-1])) if sc['shots'] else 0
        json.dump(sc, open(os.path.join(run_dir, 'result.json'), 'w'), indent=1)
        res['scenarios'][name] = sc
        print('  %-5s %-12s exit %d, %d shots, %.0f s' % (ver, name, rc, len(sc['shots']), sc['seconds']), flush=True)
    return res


def health(sc):
    """Problems that are bugs whatever the baseline says."""
    p = []
    if sc['exit'] != 0:
        p.append('exit code %d' % sc['exit'])
    if not sc['shots']:
        p.append('no screenshots')
    elif sc['last_colours'] < 4:
        p.append('last picture is blank (%d colours)' % sc['last_colours'])
    if sc['audio']['peak'] == 0:
        p.append('no sound at all')
    m = sc['metrics']
    if m['features']:
        p.append('features not drawn: ' + ', '.join(m['features']))
    if m['illegal'] > 0:
        p.append('%d illegal sound-CPU instructions' % m['illegal'])
    return p


def compare(ver, name, sc, out):
    """Differences from the baseline: [(kind, text, shot or None)]."""
    base = os.path.join(out, 'baseline', ver, name)
    cur = os.path.join(out, 'runs', ver, name)
    if not os.path.isfile(os.path.join(base, 'result.json')):
        return None
    old = json.load(open(os.path.join(base, 'result.json')))
    ch = []
    for f in sorted(set(old['shots']) | set(sc['shots'])):
        a, b = os.path.join(base, f), os.path.join(cur, f)
        if not os.path.isfile(a) or not os.path.isfile(b):
            ch.append(('shot', '%s only in the %s run' % (f, 'new' if os.path.isfile(b) else 'baseline'), None))
        elif open(a, 'rb').read() != open(b, 'rb').read():
            n = diff_image(a, b, os.path.join(cur, 'diff_' + f))
            ch.append(('shot', '%s: %s pixels changed' % (f, n if n >= 0 else 'size'), f))
    if old['audio']['sha1'] != sc['audio']['sha1']:
        ch.append(('sound', 'sound changed: rms %s -> %s, peak %s -> %s, %s -> %s s' % (
            old['audio']['rms'], sc['audio']['rms'], old['audio']['peak'], sc['audio']['peak'],
            old['audio']['seconds'], sc['audio']['seconds']), None))
    om, nm = old['metrics'], sc['metrics']
    if nm['interpreted'] > om['interpreted'] * 1.5 + 100000:
        ch.append(('code', 'interpreted instructions %d -> %d (less recompiled code runs)' % (om['interpreted'], nm['interpreted']), None))
    # code checks that miss: the USA disc has some by design (its NetLink front end's code is overwritten by the
    # game), so only a rise counts
    if nm['mismatches'] > om['mismatches'] * 1.5 + 50:
        ch.append(('code', 'code-check mismatches %d -> %d' % (om['mismatches'], nm['mismatches']), None))
    if om.get('lfo_fm') != nm.get('lfo_fm'):
        ch.append(('sound', 'LFO/FM use %s -> %s' % (om.get('lfo_fm'), nm.get('lfo_fm')), None))
    return ch


def write_report(out, results, problems, changes, args):
    def rel(p):
        return os.path.relpath(p, out).replace(os.sep, '/')
    h = ['<!doctype html><meta charset="utf-8"><title>SBPC deep test</title><style>',
         'body{font:14px system-ui,sans-serif;margin:16px;background:#fff;color:#111}',
         '@media(prefers-color-scheme:dark){body{background:#151515;color:#ddd}td,th{border-color:#444!important}}',
         'table{border-collapse:collapse}td,th{border:1px solid #ccc;padding:4px 8px;text-align:left}',
         '.ok{color:#1a7f37}.ch{color:#b26b00}.bad{color:#d1242f;font-weight:600}',
         'img{image-rendering:pixelated;width:320px;margin:2px}.row{display:flex;flex-wrap:wrap;gap:4px}</style>',
         '<h1>SBPC deep test</h1><p>%s · programs from %s</p>' % (time.strftime('%Y-%m-%d %H:%M'), html.escape(args.exe_dir))]
    names = list(scenarios())
    h.append('<table><tr><th>Version</th><th>Build</th>' + ''.join('<th>%s</th>' % n for n in names) + '</tr>')
    for ver in ORDER:
        r = results.get(ver)
        if not r:
            continue
        h.append('<tr><td>%s<br><small>%s</small></td><td>%s</td>' % (ver, html.escape(r['disc']), html.escape(r['build'])))
        for n in names:
            if n not in r['scenarios']:
                h.append('<td>-</td>')
                continue
            p, c = problems.get((ver, n), []), changes.get((ver, n))
            cell = ('<span class="bad">FAIL</span>' if p else '<span class="ch">changed (%d)</span>' % len(c) if c
                    else '<span class="ok">new baseline</span>' if c is None else '<span class="ok">same</span>')
            h.append('<td><a href="#%s-%s">%s</a></td>' % (ver, n, cell))
        h.append('</tr>')
    h.append('</table>')
    for ver in ORDER:
        r = results.get(ver)
        if not r:
            continue
        if 'build_failed' in r:
            h.append('<h2 class="bad">%s: build failed</h2><pre>%s</pre>' % (ver, html.escape(r['build_failed'])))
        for n, sc in r['scenarios'].items():
            cur = os.path.join(out, 'runs', ver, n)
            h.append('<h2 id="%s-%s">%s · %s</h2>' % (ver, n, ver, n))
            m = sc['metrics']
            h.append('<p>exit %d · %d shots · %.0f s · sound %s s, rms %s, peak %s · interpreted %s · LFO/FM %s</p>' % (
                sc['exit'], len(sc['shots']), sc['seconds'], sc['audio']['seconds'], sc['audio']['rms'],
                sc['audio']['peak'], m['interpreted'], m['lfo_fm']))
            for p in problems.get((ver, n), []):
                h.append('<p class="bad">%s</p>' % html.escape(p))
            c = changes.get((ver, n)) or []
            for kind, text, shot in c:
                h.append('<p class="ch">%s</p>' % html.escape(text))
                if shot:
                    base = os.path.join(out, 'baseline', ver, n, shot)
                    h.append('<div class="row"><img src="%s" title="baseline"><img src="%s" title="now"><img src="%s" title="changed pixels"></div>'
                             % (rel(base), rel(os.path.join(cur, shot)), rel(os.path.join(cur, 'diff_' + shot))))
            if not c:
                h.append('<div class="row">' + ''.join('<img src="%s" title="%s">' % (rel(os.path.join(cur, s)), s)
                                                     for s in sc['shots'][::max(1, len(sc['shots']) // 8)]) + '</div>')
    open(os.path.join(out, 'report.html'), 'w', encoding='utf-8').write('\n'.join(h))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--games', default=os.path.join(ROOT, 'games'), help='folder with your discs')
    ap.add_argument('--exe-dir', default=os.path.join(ROOT, 'builds'), help='built SBPC (sbpc-cli, sbpc-tcc, tcc/)')
    ap.add_argument('--out', default=os.path.join(ROOT, 'recompiled', 'deep-test'))
    ap.add_argument('--only', help='versions, e.g. usa,jpn')
    ap.add_argument('--scenarios', help='scenarios, e.g. intro,battle')
    ap.add_argument('--stages', help='Normal Game stages to warp to in 16:9 besides %s: "all" or e.g. 2-3,5-9'
                    % ','.join('%d-%d' % w for w in DEFAULT_WARPS))
    ap.add_argument('--accept', action='store_true', help='make this run the baseline')
    args = ap.parse_args()
    if args.stages:
        extra = [(w, st) for w in STAGES for st in range(1, STAGES[w] + 1)] if args.stages == 'all' else                 [tuple(int(x) for x in t.split('-')) for t in args.stages.split(',')]
        for w, st in extra:
            if w not in STAGES or not 1 <= st <= STAGES[w]:
                print('no stage %d-%d (worlds 1-5; %s stages)' % (w, st, ', '.join(map(str, STAGES.values()))))
                return 2
            if (w, st) not in WARPS:
                WARPS.append((w, st))
    args.scenarios = set(args.scenarios.split(',')) if args.scenarios else None
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)

    bin_dir = os.path.join(out, 'bin')   # a private copy: never lock the user's builds\ programs
    shutil.rmtree(bin_dir, ignore_errors=True)
    os.makedirs(bin_dir)
    for n in ('sbpc-cli' + EXE, 'sbpc' + EXE, 'sbpc-tcc' + EXE):
        src = os.path.join(args.exe_dir, n)
        if os.path.isfile(src) and not (n == 'sbpc' + EXE and os.name == 'nt'):
            shutil.copy2(src, bin_dir)
    if os.path.isdir(os.path.join(args.exe_dir, 'tcc')):
        shutil.copytree(os.path.join(args.exe_dir, 'tcc'), os.path.join(bin_dir, 'tcc'))
    cli = os.path.join(bin_dir, ('sbpc-cli' if os.name == 'nt' else 'sbpc') + EXE)
    if not os.path.isfile(cli):
        print('no %s in %s: build SBPC first' % (os.path.basename(cli), args.exe_dir))
        return 2

    discs = find_discs(cli, args.games)
    args.extras_disc = find_extras_disc(cli, args.games)
    if args.only:
        discs = {v: p for v, p in discs.items() if v in args.only.split(',')}
    if not discs:
        print('no supported discs in %s' % args.games)
        return 2
    missing = [v for v in ORDER if v not in discs and not args.only]
    print('versions: %s%s' % (', '.join(v for v in ORDER if v in discs), ' (missing: %s)' % ', '.join(missing) if missing else ''), flush=True)

    t0 = time.time()
    with concurrent.futures.ThreadPoolExecutor(max_workers=len(discs)) as ex:
        futs = {v: ex.submit(run_version, v, p, args, out) for v, p in discs.items()}
        results = {v: f.result() for v, f in futs.items()}

    problems, changes = {}, {}
    failed = False
    for ver, r in results.items():
        if 'build_failed' in r:
            failed = True
        for n, sc in r['scenarios'].items():
            problems[(ver, n)] = health(sc)
            changes[(ver, n)] = compare(ver, n, sc, out)
            failed |= bool(problems[(ver, n)])
    write_report(out, results, problems, changes, args)

    print('\n%-6s %-12s %s' % ('', '', 'result'))
    for ver in ORDER:
        r = results.get(ver)
        if not r:
            continue
        print('%-6s build: %s' % (ver, r['build']))
        for n, sc in r['scenarios'].items():
            p, c = problems[(ver, n)], changes[(ver, n)]
            state = 'FAIL: ' + '; '.join(p) if p else ('changed: ' + '; '.join(t for _, t, _ in c[:3]) + (' ...' if len(c) > 3 else '')) if c \
                else 'new baseline' if c is None else 'same'
            print('%-6s %-12s %s' % ('', n, state))
    print('\nreport: %s  (%.0f s)' % (os.path.join(out, 'report.html'), time.time() - t0))

    if args.accept or any(c is None for c in changes.values()):
        for ver, r in results.items():
            for n in r['scenarios']:
                if args.accept or changes[(ver, n)] is None:
                    dst = os.path.join(out, 'baseline', ver, n)
                    shutil.rmtree(dst, ignore_errors=True)
                    shutil.copytree(os.path.join(out, 'runs', ver, n), dst,
                                    ignore=shutil.ignore_patterns('diff_*'))
        print('baseline %s' % ('updated' if args.accept else 'started for new scenarios'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
