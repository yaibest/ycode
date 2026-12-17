#!/usr/bin/env python3
"""Exports some of ycode's own threads from a real data dir into a demo data dir, for the website's
screenshots and recordings (research/ycode-官网设计.html 13).

    python3 -I tools/site/demo-export.py --home <demo home> [--src ~/.ycode/state.sqlite] [--list tools/site/demo-threads.json]
                                         [--lang zh|en] [--at <unix seconds>]

Writes <demo home>/.ycode/state.sqlite, copies the attachments those threads use, and writes
<demo home>/../export-report.html. The source database is only read (SQLite's backup API, a snapshot).

What it changes: only the listed threads of the listed project stay (everything else, bots and other
projects included, is deleted); paths, user names and e-mail addresses are rewritten; a token-shaped
string is masked; Winc and work-project names are rewritten in tool output (a listed thread's own words
must not contain them: the report flags it if one does); worktree threads become plain ones; times are
shifted so the newest thread was updated at --at (default: now). Nothing here is ever written back.
"""
import argparse, hashlib, html, json, os, re, shutil, sqlite3, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
IT_USER, IT_TEXT = 1, 2

KEYISH = re.compile(r'(sk-[A-Za-z0-9_-]{20,}|AKIA[0-9A-Z]{16}|gh[pousr]_[A-Za-z0-9]{30,}|eyJ[A-Za-z0-9_-]{20,}\.[A-Za-z0-9_.-]+|xox[abp]-[A-Za-z0-9-]{20,})')
NAMED_SECRET = re.compile(r'((?:secret|token|api[_-]?key|password|passwd)[^\n]{0,40}?["\'])([A-Za-z0-9_\-./+=]{16,})(["\'])', re.I)   # a quoted value named so
MAIL = re.compile(r'[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}')
WINC = re.compile(r'(https?://github\.com/DEEIX-AI/)?(?<![A-Za-z])winc(?![A-Za-z])(-syntax)?', re.I)   # not SIGWINCH; yes winc_x, winc调研
WORK = re.compile(r'XiaoJu|sxc[a-z]?-[A-Za-z_]+|小橘', re.I)
MAIL_KEEP = ('noreply@anthropic.com', 'demo@example.com', 't@t')


DEMO_NAMES = ['acme-shop', 'tern', 'atlas-api', 'quill', 'pixel-notes', 'lumen-docs', 'orbit', 'harbor', 'kite', 'mosaic',
              'relay', 'sable', 'tundra', 'vela', 'willow', 'zephyr']
GENERIC = {'gpt', 'modeltest', 'test', 'demo'}   # project names that are also ordinary words: not rewritten
SX = re.compile(r'(?<![A-Za-z0-9_.])(?:SX[A-Z]?(?![A-Za-z0-9])|sx[a-z]?(?=-[a-z]))')   # "SX", or the prefix of sx-api; not D.sx, not an id's sx473   # how the author's work projects are called together ("your five SX projects")


def other_names(db, keep_pid):
    """Every other project's name and folder name, longest first, each with the demo name it becomes."""
    names = set()
    for name, path in db.execute('select name, path from projects where id <> ?', (keep_pid,)):
        for n in (name, os.path.basename(path.rstrip('/'))):
            n = (n or '').strip().rstrip('/')
            if len(n) >= 3:
                names.add(n)
    out = []
    for i, n in enumerate(sorted(names, key=len, reverse=True)):
        if n.lower() in GENERIC or re.fullmatch(r'bot-\d+', n):   # (a bot's folder: bots/bot-1)
            continue
        out.append((re.compile(r'(?<![A-Za-z0-9_-])' + re.escape(n) + r'(?![A-Za-z0-9_])', re.I), DEMO_NAMES[i % len(DEMO_NAMES)], n))
    return out


DEMO_AGENTS = ('claude-code', 'codex-cli', 'antigravity', 'omp')


def demo_ui_state(db, at):
    """What the agents reported, so the pickers show the real models and commands: the catalog (as of --at, so no probe
    replaces it), the agents' options (permission mode back to the default) and "/" commands. Nothing of the person's
    own: no window, settings, limits or other agents (profiles)."""
    rows = dict(db.execute("select key, value from ui_state where key in ('agent_catalog', 'agent_options')").fetchall())
    out = []
    cat = json.loads(rows.get('agent_catalog') or '{}')
    cat = {k: dict(v, at=at) for k, v in cat.items() if k in DEMO_AGENTS}
    out.append(('agent_catalog', json.dumps(cat, ensure_ascii=False)))
    opts = json.loads(rows.get('agent_options') or '{}')
    keep = {}
    for k, v in opts.items():
        agent = k.split(':', 1)[1] if k.startswith('cmds:') else k
        if agent not in DEMO_AGENTS or k.startswith('limits:'):
            continue
        if not k.startswith('cmds:'):
            for o in v:
                if o.get('category') == 'mode':
                    o['currentValue'] = next((x['value'] for x in o.get('options', []) if x.get('value') in ('default', 'workspace-write', 'on-request')), o.get('currentValue'))
        keep[k] = v
    out.append(('agent_options', json.dumps(keep, ensure_ascii=False)))
    out.append(('agent_prefs', json.dumps({'agents': {'claude-code': {'model': 'default', 'mode': 'default'}}, 'agent': 'claude-code'})))
    return out


def text_fixer(src_project, home, others):
    user = os.path.basename(os.path.expanduser('~'))
    rules = [
        (re.compile(re.escape(src_project.rstrip('/'))), '~/code/ycode'),
        (re.compile(re.escape(os.path.expanduser('~'))), '~'),
        (re.compile(r'/Volumes/[^\s"\'`)\]]+'), '~/code/other'),
        (re.compile(r'\b' + re.escape(user) + r'\b'), 'demo'),
        (re.compile(r'\byuWorm\b'), 'demo'),
    ]
    counts = {'path': 0, 'user': 0, 'mail': 0, 'key': 0, 'winc': 0, 'work': 0, 'project': 0}

    def fix(s, visible):
        if not s:
            return s, []
        flags = []
        for i, (rx, to) in enumerate(rules):
            s, n = rx.subn(to, s)
            counts['path' if i < 3 else 'user'] += n
        s, n = KEYISH.subn('sk-•••• (removed)', s); counts['key'] += n
        s, n = NAMED_SECRET.subn(lambda m: m.group(1) + '•••• (removed)' + m.group(3), s); counts['key'] += n
        def mail(m):
            if m.group(0) in MAIL_KEEP:
                return m.group(0)
            counts['mail'] += 1
            return 'demo@example.com'
        s = MAIL.sub(mail, s)
        if WINC.search(s):
            if visible:
                flags.append('Winc in the conversation')
            s, n = WINC.subn('upstream', s); counts['winc'] += n
        if WORK.search(s):
            if visible:
                flags.append('a work project in the conversation')
            s, n = WORK.subn('other-project', s); counts['work'] += n
        for rx, to, name in others:
            if rx.search(s):
                if visible:
                    flags.append('another project named in the conversation: ' + name)
                s, n = rx.subn(to, s); counts['project'] += n
        if SX.search(s):
            if visible:
                flags.append('"SX" in the conversation (the work projects): rewritten to "AC"')
            s, n = SX.subn(lambda m: 'AC' if m.group(0)[0] == 'S' else 'ac', s); counts['work'] += n
        return s, flags
    return fix, counts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--home', required=True)
    ap.add_argument('--src', default=os.path.expanduser('~/.ycode/state.sqlite'))
    ap.add_argument('--list', default=os.path.join(ROOT, 'tools/site/demo-threads.json'))
    ap.add_argument('--lang', default='zh', choices=['zh', 'en'])
    ap.add_argument('--at', type=int, default=int(time.time()))
    ap.add_argument('--translations', default=os.path.join(ROOT, 'tmp/site-cache/translations.json'),
                    help='English for the Chinese messages (tools/site/demo-translate.py), used with --lang en')
    a = ap.parse_args()

    home = os.path.abspath(a.home)
    data = os.path.join(home, '.ycode')
    os.makedirs(os.path.join(data, 'attachments'), exist_ok=True)
    dst_path = os.path.join(data, 'state.sqlite')
    for suffix in ('', '-wal', '-shm'):
        if os.path.exists(dst_path + suffix):
            os.remove(dst_path + suffix)

    spec = json.load(open(a.list, encoding='utf-8'))
    keep = {t['id']: t for t in spec['threads']}

    src = sqlite3.connect('file:' + a.src + '?mode=ro', uri=True)
    dst = sqlite3.connect(dst_path)
    src.backup(dst)
    src.close()
    dst.text_factory = lambda b: b.decode('utf-8', 'replace')
    c = dst.cursor()

    rows = c.execute('select id, project_id, parent from threads where id in (%s)' % ','.join('?' * len(keep)), list(keep)).fetchall()
    missing = sorted(set(keep) - {r[0] for r in rows})
    if missing:
        sys.exit('demo-export: no such threads: %s' % missing)
    projects = {r[1] for r in rows}
    if len(projects) != 1:
        sys.exit('demo-export: the threads must all be in one project, got %s' % sorted(projects))
    pid = projects.pop()
    src_project = c.execute('select path from projects where id=?', (pid,)).fetchone()[0]
    project_path = os.path.join(home, spec['project']['path'].replace('~/', '', 1))

    others = other_names(c, pid)
    kept_state = demo_ui_state(c, a.at)
    ids = ','.join(str(i) for i in keep)
    c.execute('pragma foreign_keys=off')
    for sql in (
        'delete from items where thread_id not in (%s)' % ids,
        'delete from checkpoints where thread_id not in (%s)' % ids,
        'delete from translations where thread_id not in (%s)' % ids,
        'delete from threads where id not in (%s)' % ids,
        'delete from projects where id <> %d' % pid,
        'delete from worktrees', 'delete from automations', 'delete from bot_runs', 'delete from bots',
        'delete from bot_memory_history', 'delete from bot_memory_pending', 'delete from ui_state',
    ):
        c.execute(sql)
    c.executemany('insert or replace into ui_state(key, value) values(?, ?)', kept_state)
    c.execute('update projects set name=?, path=?, icon=null, sort_order=0 where id=?', (spec['project']['name'], project_path, pid))
    # a subagent whose parent is not exported becomes a thread of its own
    c.execute('update threads set parent=0, parent_seq=0 where parent<>0 and parent not in (%s)' % ids)
    c.execute("update threads set worktree=null, worktree_id=0, branch='master', handoff_from=-1, queue=null, queue_held=0, "
              "turn_open=0, parked=null, limit_until=0, limit_item=0, resume_at=null, deleted=0, archived=0, snooze_until=0")

    fix, counts = text_fixer(src_project, home, others)
    english = {}
    if a.lang == 'en':
        if os.path.exists(a.translations):
            english = json.load(open(a.translations, encoding='utf-8'))
        else:
            print('demo-export: no %s: the messages stay Chinese (run tools/site/demo-translate.py)' % a.translations)
    counts['translated'] = 0
    flagged = []
    for tid, t in keep.items():
        c.execute('update threads set title=? where id=?', (t[a.lang], tid))
    attach = set()
    cur = dst.cursor()
    for rowid, tid, seq, kind, text, title, inp, out, detail in cur.execute(
            'select rowid, thread_id, seq, kind, text, title, input, output, detail from items').fetchall():
        visible = kind in (IT_USER, IT_TEXT)
        relinked = None
        if kind == IT_USER and inp and inp.startswith('['):   # a message's attachments: [{path, label}]
            try:
                relinked = _relink(inp, data, attach)
            except (ValueError, AttributeError):
                relinked = None
        new = []
        for i, v in enumerate((text, title, inp, out, detail)):
            if i == 2 and relinked is not None:
                new.append(relinked)
                continue
            s, fl = fix(v, visible and i == 0)
            if i == 0 and visible and english and s:   # the English for it, keyed by the Chinese export's text
                tr = english.get(hashlib.sha1(s.encode('utf-8')).hexdigest())
                if tr:
                    s = tr
                    counts['translated'] += 1
            new.append(s)
            for f in fl:
                flagged.append((tid, seq, f))
        c.execute('update items set text=?, title=?, input=?, output=?, detail=? where rowid=?', (*new, rowid))

    # each thread's permission mode back to its agent's default: a picture of "full access" is not what to show
    MODE_DEFAULT = {'claude-code': 'default', 'codex-cli': 'workspace-write'}
    for tid, agent, want, now in c.execute('select id, agent_id, want_config, config_now from threads').fetchall():
        new = []
        for v in (want, now):
            try:
                d = json.loads(v) if v else None
            except ValueError:
                d = None
            if isinstance(d, dict) and 'mode' in d and agent in MODE_DEFAULT:
                d['mode'] = MODE_DEFAULT[agent]
                v = json.dumps(d)
            new.append(v)
        c.execute('update threads set want_config=?, config_now=? where id=?', (*new, tid))

    # times: the newest thread was updated at --at
    newest = c.execute('select max(updated) from threads').fetchone()[0] or a.at
    shift = a.at - newest
    c.execute('update threads set created=created+?, updated=updated+?', (shift, shift))
    c.execute('update projects set created=coalesce(created, 0)+?', (shift,))
    dst.commit()

    c.execute('vacuum')
    # the full-text index is contentless and keyed by items' rowid, which vacuum may renumber
    c.execute('delete from items_fts')
    c.execute('insert into items_fts(rowid, text) select rowid, text from items where kind in (1, 2, 10) and text is not null')
    dst.commit()

    copied = 0
    for name in sorted(attach):
        s = os.path.expanduser('~/.ycode/attachments/' + name)
        if os.path.exists(s):
            shutil.copy2(s, os.path.join(data, 'attachments', name))
            copied += 1

    stats = c.execute('select count(*), coalesce(sum(items),0), coalesce(sum(turns),0) from threads').fetchone()
    ncp = c.execute('select count(*) from checkpoints').fetchone()[0]
    ns = [r[0] for r in c.execute('select distinct refs_ns from threads where refs_ns is not null')]
    dst.close()
    write_report(home, a, spec, keep, stats, ncp, counts, flagged, attach, copied, ns)
    print('demo-export: %d threads, %d items, %d checkpoints, %d attachments -> %s' % (stats[0], stats[1], ncp, copied, dst_path))
    if flagged:
        print('demo-export: %d items need a look (see export-report.html)' % len(flagged))


def _relink(inp, data, attach):
    """Points a message's attachments at the demo data dir's copies; notes which files to copy."""
    lst = json.loads(inp)
    real = os.path.expanduser('~/.ycode/attachments/')
    for att in lst:
        p = att.get('path', '')
        if p.startswith(real):
            attach.add(os.path.basename(p))
            att['path'] = os.path.join(data, 'attachments', os.path.basename(p))
        elif p:
            att['path'] = '~/' + os.path.basename(p)   # a file from elsewhere: only its name shows
    return json.dumps(lst, ensure_ascii=False)


def write_report(home, a, spec, keep, stats, ncp, counts, flagged, attach, copied, ns):
    e = html.escape
    rows = ''.join('<tr><td>%d</td><td>%s</td><td>%s</td><td>%s</td></tr>' % (t['id'], e(t['zh']), e(t['en']), e(t.get('why', ''))) for t in spec['threads'])
    fl = ''.join('<tr><td>%d</td><td>%d</td><td>%s</td></tr>' % f for f in flagged) or '<tr><td colspan="3">none</td></tr>'
    imgs = ''.join('<img src=".ycode/attachments/%s" alt="">' % e(n) for n in sorted(attach))
    out = os.path.join(home, 'export-report.html')
    with open(out + '.tmp', 'w', encoding='utf-8') as f:
        f.write('''<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>演示数据导出报告</title><style>
:root{--bg:#f6f6f4;--card:#fff;--text:#1f2126;--muted:#5f6470;--line:#e2e3e0;--code:#efefeb}
@media (prefers-color-scheme: dark){:root:not([data-theme="light"]){--bg:#15171c;--card:#1b1e24;--text:#d4d8df;--muted:#959ca8;--line:#2c3038;--code:#23272e}}
:root[data-theme="dark"]{--bg:#15171c;--card:#1b1e24;--text:#d4d8df;--muted:#959ca8;--line:#2c3038;--code:#23272e}
body{margin:0;background:var(--bg);color:var(--text);font:14px/1.6 -apple-system,"PingFang SC",sans-serif}
main{max-width:1080px;margin:0 auto;padding:32px 16px}
table{border-collapse:collapse;width:100%;background:var(--card);margin:10px 0 24px}
th,td{border-bottom:1px solid var(--line);padding:6px 10px;text-align:left;vertical-align:top}
th{background:var(--code)}
.imgs{display:grid;grid-template-columns:repeat(auto-fill,minmax(220px,1fr));gap:10px}
.imgs img{width:100%;border:1px solid var(--line);border-radius:6px;background:var(--card)}
</style></head><body><main>''')
        f.write('<h1>演示数据导出报告</h1><p>语言 %s · 时间平移到 %s · 会话 %d、条目 %d、turn %d、检查点 %d · 检查点 ref 命名空间 %s</p>' % (
            a.lang, time.strftime('%Y-%m-%d %H:%M', time.localtime(a.at)), stats[0], stats[1], stats[2], ncp, e(', '.join(ns))))
        f.write('<h2>改写</h2><table><tr><th>类</th><th>次数</th></tr>%s</table>' % ''.join('<tr><td>%s</td><td>%d</td></tr>' % kv for kv in counts.items()))
        f.write('<h2>要人工看的条目</h2><p>对话正文（人和 agent 说的话）里出现了不该上镜的名字，已改写，但最好换掉这个会话或确认改写后的句子通顺。</p><table><tr><th>会话</th><th>条目</th><th>原因</th></tr>%s</table>' % fl)
        f.write('<h2>会话</h2><table><tr><th>id</th><th>中文标题</th><th>英文标题</th><th>为什么选</th></tr>%s</table>' % rows)
        f.write('<h2>附件（%d 张，逐张看）</h2><div class="imgs">%s</div>' % (copied, imgs))
        f.write('</main></body></html>')
    os.replace(out + '.tmp', out)


if __name__ == '__main__':
    main()
