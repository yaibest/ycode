#!/usr/bin/env python3
"""Writes a release's update manifest (docs/releasing.md; read by core/update/update.c, checked by core/update/manifest.c):
dist/update.json for the packages in dist/, then .github/workflows/release.yml signs it (minisign) and puts both on the
release. Its schema (1):

  {schema, version, channel (stable | preview: a version with a "-"), date, notes {en, zh} (the changelog's pages),
   summary {en, zh} (the changelog's first paragraph), critical, rollout (0-100), min_from,
   files {<platform>: {kind (app-zip | nsis | notify), url, size, sha256}}}

    tools/update-manifest.py --version 0.3.0 --dist dist [--repo yaibest/ycode] [--site https://code.yai.best]
                             [--rollout 100] [--critical] [--min-from 0.2.0]
"""
import argparse, datetime, hashlib, json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def summary(version, lang):
    """the changelog's first paragraph after its front matter, one line"""
    path = os.path.join(ROOT, 'changelog', '%s.%s.md' % (version, lang))
    try:
        text = open(path, encoding='utf-8').read()
    except OSError:
        return ''
    parts = text.split('---', 2)
    body = parts[2] if len(parts) == 3 else text
    para = []
    for line in body.strip().splitlines():
        if not line.strip() or line.startswith('#'):
            if para:
                break
            continue
        para.append(line.strip())
    return ' '.join(para)[:400]


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--version', required=True)
    ap.add_argument('--dist', required=True)
    ap.add_argument('--repo', default='yaibest/ycode')
    ap.add_argument('--site', default='https://code.yai.best')
    ap.add_argument('--rollout', type=int, default=100)
    ap.add_argument('--critical', action='store_true')
    ap.add_argument('--min-from', default='')
    a = ap.parse_args()
    v = a.version
    if not re.fullmatch(r'\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?', v):
        sys.exit('update-manifest: not a version: %s' % v)
    base = 'https://github.com/%s/releases/download/v%s/' % (a.repo, v)
    page = a.site.rstrip('/') + '/download/'
    files = {}
    found = {
        'macos-arm64': ('app-zip', 'ycode-%s-macos-arm64.zip' % v),
        'windows-x64': ('nsis', 'ycode-%s-windows-x64-setup.exe' % v),
    }
    for platform, (kind, name) in found.items():
        path = os.path.join(a.dist, name)
        if not os.path.exists(path):
            sys.exit('update-manifest: %s is missing' % path)
        files[platform] = {'kind': kind, 'url': base + name, 'size': os.path.getsize(path), 'sha256': sha256(path)}
    for platform in ('linux-x64', 'linux-arm64'):   # the system's packages: told only
        files[platform] = {'kind': 'notify', 'url': page}
    anchor = '#v' + v
    m = {
        'schema': 1,
        'version': v,
        'channel': 'preview' if '-' in v else 'stable',
        'date': datetime.date.today().isoformat(),
        'notes': {'en': a.site.rstrip('/') + '/changelog/' + anchor, 'zh': a.site.rstrip('/') + '/zh/changelog/' + anchor},
        'summary': {'en': summary(v, 'en'), 'zh': summary(v, 'zh')},
        'critical': a.critical,
        'rollout': max(0, min(100, a.rollout)),
        'files': files,
    }
    if a.min_from:
        m['min_from'] = a.min_from
    out = os.path.join(a.dist, 'update.json')
    with open(out, 'w', encoding='utf-8') as f:
        json.dump(m, f, ensure_ascii=False, separators=(',', ':'))
    print(out)


if __name__ == '__main__':
    main()
