#!/usr/bin/env python3
"""Makes the website's screenshots and videos (docs/site-media.md): every scene of src/ui/test/scenes.c in the demo
environment (tools/site/demo-env.sh), for each language and the themes the scene asks for, in parallel; then, with
--publish, the files the site serves and their list (media.json).

    tools/site/media.py [--langs zh,en] [--only a,b] [--bin build-rel/ycode] [--jobs 6] [--videos 2] [--force] [--master]
    tools/site/media.py --publish [--out tmp/site-media]

Each job gets a demo environment of its own: one per worker slot and language, built once and kept as a pristine copy,
restored by an APFS clone (cp -c, instant) before each scene; the paths inside stay the same because the copy lives at
the path it was built for. A scene whose inputs did not change (the binary, the demo's data and scripts, the scene's
language and theme) is skipped; --force shoots it again.

Output: <out>/<lang>/<theme>/<scene's pictures>.png (2880 wide) and <video>.av1.mp4 / .mp4 / .avif / .jpg (1440 wide).
--publish: <out>/web/<lang>/<theme>/: each picture as AVIF at 800, 1600 and 2400 wide and a 1600 JPEG; each video as
made; media.json with sizes and bytes; the budgets checked (a file over its budget is listed, and --strict fails).
"""
import argparse, concurrent.futures, hashlib, json, os, shutil, subprocess, sys, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SITE = os.path.join(ROOT, 'tools', 'site')

# scene, video?, themes. The site is dark: a light picture only where one is shown (the light / dark comparison);
# "themes" sets its own themes.
SCENES = [
    ('layout-c', False, ('dark', 'light')), ('layout-a', False, ('dark',)), ('layout-bench', False, ('dark',)),
    ('worktree', False, ('dark',)), ('editor', False, ('dark',)), ('terminal', False, ('dark',)), ('git', False, ('dark',)),
    ('palette', False, ('dark',)), ('settings', False, ('dark',)), ('search', False, ('dark',)), ('usage', False, ('dark',)),
    ('bot', False, ('dark',)), ('themes', False, ('dark',)),
    ('turn-video', True, ('dark',)), ('dock-video', True, ('dark',)), ('dock-bottom-video', True, ('dark',)),
    ('checkpoint-video', True, ('dark',)), ('annotate-video', True, ('dark',)), ('layouts-video', True, ('dark',)),
    ('long-scroll', True, ('dark',)),
]
# what goes into a scene's result besides its name, language and theme: changed, it is shot again
INPUTS = ['demo-threads.json', 'demo-scripts.json', 'demo-export.py', 'demo-env.sh', 'demo-usage.py', 'record.sh']
BUDGET = {'av1.mp4': 400_000, 'avif-1600': 120_000}   # bytes: a video as served, a 1600-wide picture
# videos that are mostly motion (a fast scroll, whole-window layout changes) cost more per second: their own budget
CLIP_BUDGET = {'long-scroll': 600_000, 'layouts-video': 500_000}
WIDTHS = (800, 1600, 2400)

print_lock = threading.Lock()


def say(*a):
    with print_lock:
        print(*a, flush=True)


def sha_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


class Slots:
    """Worker slots, each with its demo environment per language; a slot is taken by one job at a time."""
    def __init__(self, n, langs):
        self.free = list(range(n))
        self.cv = threading.Condition()
        self.langs = langs

    @staticmethod
    def root(slot, lang):
        return os.path.join(ROOT, 'tmp', 'demo-env', '%s-w%d' % (lang, slot))

    def build(self, slot, lang):
        r = self.root(slot, lang)
        for p in (r, r + '.pristine'):
            shutil.rmtree(p, ignore_errors=True)
        os.makedirs(os.path.dirname(r), exist_ok=True)
        p = run([os.path.join(SITE, 'demo-env.sh'), '--root', r, '--lang', lang])
        if p.returncode:
            sys.exit('media: demo-env failed:\n' + p.stdout[-2000:] + p.stderr[-2000:])
        subprocess.run(['cp', '-cR', r, r + '.pristine'], check=True)   # (APFS clone: instant, no space)

    def take(self):
        with self.cv:
            while not self.free:
                self.cv.wait()
            return self.free.pop()

    def give(self, slot):
        with self.cv:
            self.free.append(slot)
            self.cv.notify()

    def fresh(self, slot, lang):
        r = self.root(slot, lang)
        shutil.rmtree(r, ignore_errors=True)
        subprocess.run(['cp', '-cR', r + '.pristine', r], check=True)
        return r


def shoot(a, slots, rec_sem, scene, video, lang, theme, key, keyfile):
    out = os.path.join(a.out, lang, theme)
    os.makedirs(out, exist_ok=True)
    slot = slots.take()
    try:
        r = slots.fresh(slot, lang)
        home = os.path.join(r, 'home')
        env = ['YCODE_SELFTEST=' + os.path.join(home, 'code', 'ycode'), 'YCODE_WINDOW=1440x900',
               'YCODE_LANG=' + ('en-US' if lang == 'en' else 'zh-CN'), 'YCODE_SCENE=' + scene, 'YCODE_SHOT_DIR=' + out]
        if theme == 'dark':
            env.append('YCODE_DARK=1')
        t0 = time.time()
        if video:
            with rec_sem:
                cmd = [os.path.join(SITE, 'record.sh'), os.path.join(out, scene)] + (['--master'] if a.master else []) + \
                      ['--', os.path.join(r, 'run'), a.bin] + env + ['YCODE_RECORD_WAIT=1']
                p = run(cmd)
        else:
            p = run([os.path.join(r, 'run'), a.bin] + env)
        notes = [l for l in (p.stdout + p.stderr).splitlines() if l.startswith(('scene: still', 'scene: no', 'scene: the', 'record:', 'panic'))]
        ok = p.returncode == 0 and not any(l.startswith('panic') for l in notes)
        if ok:
            with open(keyfile, 'w') as f:
                f.write(key)
        say('media: %-6s %s/%s/%s %.0f s %s' % ('ok' if ok else 'FAIL', lang, theme, scene, time.time() - t0, ' | '.join(notes)))
        return ok
    finally:
        slots.give(slot)


def shots_of(out_dir):
    return sorted(f for f in os.listdir(out_dir) if f.endswith('.png') and not f.endswith('-sheet.png'))


def themes_wall(out):   # the six theme pictures side by side, 3 x 2
    fs = sorted(f for f in os.listdir(out) if f.startswith('theme-') and f.endswith('.png'))
    if len(fs) != 6:
        return
    args = []
    for f in fs:
        args += ['-i', os.path.join(out, f)]
    run(['ffmpeg', '-v', 'error', '-y'] + args + ['-filter_complex',
         '[0][1][2][3][4][5]xstack=inputs=6:layout=0_0|w0_0|w0+w1_0|0_h0|w0_h0|w0+w1_h0,scale=2880:-2', os.path.join(out, 'themes-wall.png')])


def make(a):
    langs = a.langs.split(',')
    only = set(a.only.split(',')) if a.only else None
    binsum = sha_file(a.bin)
    base = hashlib.sha256((binsum + ''.join(sha_file(os.path.join(SITE, f)) for f in INPUTS) +
                           sha_file(os.path.join(ROOT, 'tests', 'mock_claude.py'))).encode()).hexdigest()
    cache = os.path.join(ROOT, 'tmp', 'site-cache', 'translations.json')
    jobs = []
    for lang in langs:
        lkey = base + (sha_file(cache) if lang == 'en' and os.path.exists(cache) else '')
        for scene, video, themes in SCENES:
            if only and scene not in only:
                continue
            for theme in themes:
                key = hashlib.sha256(('%s|%s|%s|%s' % (lkey, scene, lang, theme)).encode()).hexdigest()
                kdir = os.path.join(a.out, lang, theme, '.keys')
                os.makedirs(kdir, exist_ok=True)
                keyfile = os.path.join(kdir, scene)
                if not a.force and os.path.exists(keyfile) and open(keyfile).read() == key:
                    continue
                jobs.append((scene, video, lang, theme, key, keyfile))
    if not jobs:
        say('media: nothing changed (--force to shoot again)')
        return True
    need = sorted({j[2] for j in jobs})
    slots = Slots(min(a.jobs, len(jobs)), need)
    t0 = time.time()
    with concurrent.futures.ThreadPoolExecutor(len(slots.free) * len(need)) as ex:   # the environments, built at once
        list(ex.map(lambda sl: slots.build(*sl), [(s, l) for s in list(slots.free) for l in need]))
    say('media: %d environments in %.0f s; %d scenes to shoot' % (len(slots.free) * len(need), time.time() - t0, len(jobs)))
    rec_sem = threading.Semaphore(a.videos)
    # two rounds: the videos alone (a recording shares the CPU with nothing but another, so it keeps near real time),
    # then the pictures, as many at once as there are slots
    videos, shots = [j for j in jobs if j[1]], [j for j in jobs if not j[1]]
    ok = True
    for batch, width in ((videos, a.videos), (shots, len(slots.free))):
        if batch:
            with concurrent.futures.ThreadPoolExecutor(width) as ex:
                ok = all(list(ex.map(lambda j: shoot(a, slots, rec_sem, *j), batch))) and ok
    for lang in need:
        for theme in ('dark', 'light'):
            d = os.path.join(a.out, lang, theme)
            if os.path.isdir(d):
                themes_wall(d)
    say('media: %d scenes in %.0f s%s' % (len(jobs), time.time() - t0, '' if ok else ' (some FAILED)'))
    return ok


def publish(a):
    web = os.path.join(a.out, 'web')
    shutil.rmtree(web, ignore_errors=True)
    manifest, over, tasks = {}, [], []
    for lang in sorted(os.listdir(a.out)):
        for theme in ('dark', 'light'):
            src = os.path.join(a.out, lang, theme)
            if lang == 'web' or not os.path.isdir(src):
                continue
            dst = os.path.join(web, lang, theme)
            os.makedirs(dst, exist_ok=True)
            entry = manifest.setdefault(lang, {}).setdefault(theme, {})
            for f in shots_of(src):
                name = f[:-4]
                entry[name] = {'kind': 'shot', 'w': 2880, 'h': 1800, 'files': {}}
                for w in WIDTHS:
                    tasks.append(('avif', os.path.join(src, f), os.path.join(dst, '%s-%d.avif' % (name, w)), w, entry[name], 'avif-%d' % w))
                tasks.append(('jpg', os.path.join(src, f), os.path.join(dst, name + '-1600.jpg'), 1600, entry[name], 'jpg-1600'))
            for f in sorted(os.listdir(src)):
                if f.endswith('.av1.mp4'):
                    name = f[:-8]
                    e = entry[name] = {'kind': 'clip', 'w': 1440, 'h': 900, 'files': {}}
                    for ext in ('av1.mp4', 'mp4', 'avif', 'jpg'):
                        s = os.path.join(src, name + '.' + ext)
                        if os.path.exists(s):
                            shutil.copy2(s, os.path.join(dst, name + '.' + ext))
                            e['files'][ext] = {'path': '%s/%s/%s.%s' % (lang, theme, name, ext), 'bytes': os.path.getsize(s)}
                    d = run(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', os.path.join(src, name + '.mp4')])
                    e['seconds'] = round(float(d.stdout.strip() or 0), 1)

    def conv(t):
        kind, s, d, w, e, label = t
        if kind == 'avif':
            cmd = ['ffmpeg', '-v', 'error', '-y', '-i', s, '-vf', 'scale=%d:-2:flags=lanczos,format=yuv420p' % w,
                   '-c:v', 'libsvtav1', '-crf', '30', '-preset', '6', '-frames:v', '1', d]
        else:
            cmd = ['sips', '-s', 'format', 'jpeg', '-s', 'formatOptions', '82', '-Z', str(w), s, '--out', d]
        p = subprocess.run(cmd, capture_output=True, env=dict(os.environ, SVT_LOG='1'))
        if p.returncode == 0 and os.path.exists(d):
            rel = os.path.relpath(d, web)
            with print_lock:
                e['files'][label] = {'path': rel, 'bytes': os.path.getsize(d), 'w': w}
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as ex:
        list(ex.map(conv, tasks))
    for lang, themes in manifest.items():
        for theme, items in themes.items():
            for name, e in items.items():
                for label, budget in BUDGET.items():
                    if label == 'av1.mp4':
                        budget = CLIP_BUDGET.get(name, budget)
                    f = e['files'].get(label)
                    if f and f['bytes'] > budget:
                        over.append('%s/%s/%s %s %d KB (budget %d KB)' % (lang, theme, name, label, f['bytes'] // 1024, budget // 1024))
    with open(os.path.join(web, 'media.json'), 'w', encoding='utf-8') as f:
        json.dump(manifest, f, ensure_ascii=False, indent=1, sort_keys=True)
    total = sum(os.path.getsize(os.path.join(dp, x)) for dp, _, fs in os.walk(web) for x in fs)
    per_lang = {l: sum(os.path.getsize(os.path.join(dp, x)) for dp, _, fs in os.walk(os.path.join(web, l)) for x in fs) for l in manifest}
    # what a visit that sees all of it downloads: one format a video (AV1) and its poster, one size a picture (1600)
    seen = {l: sum(e['files'].get(k, {}).get('bytes', 0) for t in th.values() for e in t.values() for k in ('av1.mp4', 'avif', 'avif-1600'))
            for l, th in manifest.items()}
    say('media: published %s (all variants: %s; a visit seeing everything: %s), %d over budget' % (
        web, ', '.join('%s %.1f MB' % (l, b / 1e6) for l, b in per_lang.items()),
        ', '.join('%s %.1f MB' % (l, b / 1e6) for l, b in seen.items()), len(over)))
    for o in over:
        say('media: over budget: ' + o)
    return not (over and a.strict)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default=os.path.join(ROOT, 'tmp', 'site-media'))
    ap.add_argument('--bin', default=os.path.join(ROOT, 'build-rel', 'ycode'))
    ap.add_argument('--langs', default='zh,en')
    ap.add_argument('--only', default='')
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--videos', type=int, default=1, help='recordings at once (more: the CPU is shared, real time slips)')
    ap.add_argument('--force', action='store_true')
    ap.add_argument('--master', action='store_true', help='keep a ProRes master of each video')
    ap.add_argument('--publish', action='store_true')
    ap.add_argument('--strict', action='store_true', help='with --publish: fail when a file is over its budget')
    a = ap.parse_args()
    a.out = os.path.abspath(a.out)
    if a.publish:
        sys.exit(0 if publish(a) else 1)
    if not os.access(a.bin, os.X_OK):
        sys.exit('media: no %s (build it, or --bin build/ycode)' % a.bin)
    sys.exit(0 if make(a) else 1)


if __name__ == '__main__':
    main()
