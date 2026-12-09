#!/usr/bin/env python3
"""Translates the demo threads' Chinese messages to English for the website's English shots (research/ycode-官网设计.html
13): every user message and agent reply (items of kind 1 and 2) with Chinese in it, from a demo data dir that
tools/site/demo-export.py made (--lang zh), by the installed Claude Code on its cheapest model (haiku, low effort).

    tools/site/demo-translate.py <state.sqlite> [--cache tmp/site-cache/translations.json] [--jobs 4] [--limit N]

The cache maps the SHA-1 of a Chinese text to its English; a text in it is not sent again, so a rerun only translates
what is new. demo-export.py --lang en reads the cache. Thinking and tool output are not translated (shown folded).
"""
import argparse, concurrent.futures, hashlib, json, os, re, sqlite3, subprocess, sys, tempfile, threading

CJK = re.compile(r'[一-鿿]')
CHUNK = 6000   # characters of source a request
PROMPT = """Translate each item's "text" from Chinese into natural, concise English. They are messages from a developer's \
conversations with a coding agent, shown in screenshots of a developer tool. Keep Markdown, code, code spans, file paths, \
command lines, identifiers, numbers and English words exactly as they are; translate only the Chinese. Keep the same \
line breaks and list structure. Do not add or drop content. Answer with only a JSON array of {"id": ..., "text": ...}, \
one per item, in the same order, and nothing else.

Items:
"""


def sha(t):
    return hashlib.sha1(t.encode('utf-8')).hexdigest()


def ask(items):
    payload = PROMPT + json.dumps([{"id": i, "text": t} for i, t in items], ensure_ascii=False)
    with tempfile.TemporaryDirectory() as cwd:   # nowhere near a project: no CLAUDE.md, nothing to read
        r = subprocess.run(["claude", "-p", "--model", "haiku", "--effort", "low"], input=payload, capture_output=True,
                           text=True, cwd=cwd, timeout=600)
    out = r.stdout.strip()
    m = re.search(r'\[.*\]', out, re.S)
    if r.returncode != 0 or not m:
        raise RuntimeError("claude: %s %s" % (r.returncode, (r.stderr or out)[:300]))
    got = json.loads(m.group(0))
    return {g["id"]: g["text"] for g in got if isinstance(g, dict) and "id" in g and isinstance(g.get("text"), str)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('db')
    ap.add_argument('--cache', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../tmp/site-cache/translations.json'))
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--limit', type=int, default=0, help='at most this many requests (a trial)')
    a = ap.parse_args()
    cache_path = os.path.abspath(a.cache)
    os.makedirs(os.path.dirname(cache_path), exist_ok=True)
    cache = json.load(open(cache_path, encoding='utf-8')) if os.path.exists(cache_path) else {}

    db = sqlite3.connect('file:' + a.db + '?mode=ro', uri=True)
    db.text_factory = lambda b: b.decode('utf-8', 'replace')
    todo = {}
    for tid, seq, text in db.execute('select thread_id, seq, text from items where kind in (1, 2) and text is not null order by thread_id, seq'):
        if CJK.search(text) and sha(text) not in cache:
            todo[sha(text)] = text   # (the same text twice is sent once)
    chunks, cur, size = [], [], 0
    for h, t in todo.items():
        if cur and size + len(t) > CHUNK:
            chunks.append(cur); cur, size = [], 0
        cur.append((h, t)); size += len(t)
    if cur:
        chunks.append(cur)
    if a.limit:
        chunks = chunks[:a.limit]
    print('demo-translate: %d texts to do in %d requests (%d cached)' % (len(todo), len(chunks), len(cache)), flush=True)

    lock = threading.Lock()
    done = [0]

    def run(chunk):
        try:
            got = ask(chunk)
        except Exception as e:   # one retry, smaller
            print('demo-translate: retrying a request: %s' % e, flush=True)
            got = {}
            for half in (chunk[:len(chunk) // 2], chunk[len(chunk) // 2:]):
                if half:
                    try:
                        got.update(ask(half))
                    except Exception as e2:
                        print('demo-translate: gave up on %d texts: %s' % (len(half), e2), flush=True)
        with lock:
            for h, _ in chunk:
                if h in got and len(CJK.findall(got[h])) <= len(got[h]) // 10:   # (a quoted label of the Chinese interface may stay)
                    cache[h] = got[h]
            with open(cache_path + '.tmp', 'w', encoding='utf-8') as f:
                json.dump(cache, f, ensure_ascii=False)
            os.replace(cache_path + '.tmp', cache_path)
            done[0] += 1
            print('demo-translate: %d / %d requests' % (done[0], len(chunks)), flush=True)

    with concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
        list(ex.map(run, chunks))
    left = sum(1 for h in todo if h not in cache)
    print('demo-translate: done, %d cached, %d left untranslated' % (len(cache), left))


if __name__ == '__main__':
    main()
