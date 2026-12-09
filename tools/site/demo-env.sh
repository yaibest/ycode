#!/usr/bin/env bash
# Builds the website's demo environment (research/ycode-官网设计.html 13): a HOME of its own with
#   home/.ycode           the data dir: ycode's own threads from tools/site/demo-export.py
#   home/code/ycode       a clone of this repository at HEAD, with those threads' checkpoint refs
#   home/code/<name>      small generated projects for the Dock and the other projects
#   bin/                  claude, codex, omp, agy, opencode: the mock agents under the real names
# and nothing else on PATH but the system's folders, so no real agent can be started and no quota spent.
#
#   tools/site/demo-env.sh [--lang zh|en] [--root tmp/demo-env]
#   then: tmp/demo-env/run [build/ycode] [VAR=value ...]   starts ycode in it from an empty environment (env -i):
#   nothing of the caller's leaks in, YCODE_DATA_DIR above all (a ycode started from inside ycode inherits the real one)
set -euo pipefail
ROOT_REPO=$(cd "$(dirname "$0")/../.." && pwd)
DEMO="$ROOT_REPO/tmp/demo-env"
LANG_DEMO=zh
while [ $# -gt 0 ]; do
    case $1 in
        --lang) LANG_DEMO=$2; shift 2 ;;
        --root) DEMO=$(cd "$(dirname "$2")" && pwd)/$(basename "$2"); shift 2 ;;
        *) echo "demo-env: unknown argument $1" >&2; exit 2 ;;
    esac
done
H="$DEMO/home"
PY=$(command -v python3)
SYSPATH="$DEMO/bin:/usr/bin:/bin:/usr/sbin:/sbin"


rm -rf "$DEMO" && mkdir -p "$H/code" "$DEMO/bin"

# ---- the data dir: ycode's threads ----
"$PY" -I "$ROOT_REPO/tools/site/demo-export.py" --home "$H" --lang "$LANG_DEMO"

# ---- the main project: this repository, with the exported threads' checkpoints ----
git clone -q --no-checkout "$ROOT_REPO" "$H/code/ycode"
git -C "$H/code/ycode" checkout -q "$(git -C "$ROOT_REPO" rev-parse HEAD)" 2>/dev/null
git -C "$H/code/ycode" checkout -q -B master
git -C "$H/code/ycode" remote remove origin
git -C "$H/code/ycode" config user.name demo
git -C "$H/code/ycode" config user.email demo@example.com
DB="$H/.ycode/state.sqlite"
for ns in $(sqlite3 -readonly "$DB" "select distinct refs_ns from threads where refs_ns is not null and refs_ns<>''"); do
    for tid in $(sqlite3 -readonly "$DB" "select id from threads where refs_ns='$ns'"); do
        git -C "$H/code/ycode" fetch -q "$ROOT_REPO" "+refs/ycode/$ns/checkpoints/$tid/*:refs/ycode/$ns/checkpoints/$tid/*" 2>/dev/null || true
    done
done
echo "demo-env: checkpoint refs $(git -C "$H/code/ycode" for-each-ref refs/ycode | wc -l | tr -d ' ')"

# ---- the other projects: small, in different languages, so the Dock has colours and the editor variety ----
mkproj() {   # mkproj <dir> <file> <content> [<file> <content> ...]
    local d="$H/code/$1"; shift
    mkdir -p "$d"
    while [ $# -gt 1 ]; do mkdir -p "$d/$(dirname "$1")"; printf '%s\n' "$2" > "$d/$1"; shift 2; done
    git -C "$d" init -q -b main
    git -C "$d" config user.name demo && git -C "$d" config user.email demo@example.com
    git -C "$d" add -A && git -C "$d" commit -qm "Initial commit"
}
mkproj acme-shop README.md "# acme-shop
A small storefront: catalog, cart and checkout." \
    src/checkout/Summary.tsx 'import { useTotal } from "./useTotal";

export function Summary({ cart }: { cart: Cart }) {
  const total = useTotal(cart);
  return <Total value={total} />;
}' \
    package.json '{ "name": "acme-shop", "private": true, "scripts": { "dev": "vite", "test": "vitest run" } }'
mkproj tern Cargo.toml '[package]
name = "tern"
version = "0.3.1"
edition = "2021"' \
    src/main.rs 'use std::env;

fn main() {
    let args: Vec<String> = env::args().skip(1).collect();
    match args.first().map(String::as_str) {
        Some("init") => tern::init(),
        Some("sync") => tern::sync(&args[1..]),
        _ => eprintln!("usage: tern <init|sync>"),
    }
}'
mkproj atlas-api go.mod 'module example.com/atlas

go 1.22' \
    main.go 'package main

import (
	"log"
	"net/http"
)

func main() {
	http.HandleFunc("/healthz", func(w http.ResponseWriter, _ *http.Request) { w.Write([]byte("ok")) })
	log.Fatal(http.ListenAndServe(":8080", nil))
}'
mkproj quill pyproject.toml '[project]
name = "quill"
version = "1.4.0"
requires-python = ">=3.10"' \
    quill/render.py 'from dataclasses import dataclass


@dataclass
class Page:
    title: str
    body: str

    def render(self) -> str:
        return f"<h1>{self.title}</h1>\n{self.body}"'
mkproj pixel-notes Package.swift '// swift-tools-version:5.9
import PackageDescription

let package = Package(name: "PixelNotes", targets: [.executableTarget(name: "PixelNotes")])' \
    Sources/PixelNotes/Note.swift 'struct Note: Identifiable, Codable {
    let id: UUID
    var title: String
    var body: String
}'
mkproj lumen-docs README.md '# Lumen

```mermaid
flowchart LR
  Client --> Gateway --> Service --> Store
```' \
    guide/getting-started.md '# Getting started

Install the CLI, then run `lumen init` in an empty folder.'

# models.dev's catalog (public: prices, context windows), so the usage page has costs without fetching it
mkdir -p "$H/.ycode/cache"
cp "$HOME"/.ycode/cache/models.dev.* "$H/.ycode/cache/" 2>/dev/null || true

# the agents' own session logs under this HOME: what the usage page counts (Settings > Usage)
"$PY" -I "$ROOT_REPO/tools/site/demo-usage.py" "$H" "$H/code"

# four themes of a person's own (data dir's themes/, docs/design/product/custom-themes.md): the themes picture
mkdir -p "$H/.ycode/themes"
cat > "$H/.ycode/themes/dusk.json" <<'TH'
{ "id": "dusk", "name": "Dusk", "dark": true, "base": "night", "accent": "#B48CFF", "frame": "#1A1330", "card": "#221A3D", "popup": "#2A2148",
  "text": "#E4DEF2", "text_muted": "#A49BB8", "selection": "#3B3159",
  "syntax": { "keyword": "#C79BFF", "string": "#9FE3B8", "number": "#FFB77A", "comment": "#6E6587", "function": "#7FC4FF", "builtin": "#FF9CC2" } }
TH
cat > "$H/.ycode/themes/harbor.json" <<'TH'
{ "id": "harbor", "name": "Harbor", "dark": true, "base": "night", "accent": "#3FC8C0", "frame": "#0B1F24", "card": "#10292F", "popup": "#163339",
  "text": "#D5E6E8", "text_muted": "#8AA6AB", "selection": "#1F4249",
  "syntax": { "keyword": "#5FD3E8", "string": "#C8E58B", "number": "#F2B272", "comment": "#557A80", "function": "#8AB8FF", "builtin": "#E59ACF" } }
TH
cat > "$H/.ycode/themes/paper.json" <<'TH'
{ "id": "paper", "name": "Paper", "dark": false, "base": "day", "accent": "#B4532A", "frame": "#F3EEE4", "card": "#FBF8F2", "popup": "#FFFDF8",
  "text": "#2E2A24", "text_muted": "#6F675B", "selection": "#EBD9C4",
  "syntax": { "keyword": "#A3402B", "string": "#4F7A28", "number": "#9A5B00", "comment": "#9C9282", "function": "#2D5E9E", "builtin": "#7B4A9A" } }
TH
cat > "$H/.ycode/themes/meadow.json" <<'TH'
{ "id": "meadow", "name": "Meadow", "dark": false, "base": "day", "accent": "#2E8B57", "frame": "#EEF4EE", "card": "#F8FBF7", "popup": "#FFFFFF",
  "text": "#1E2B22", "text_muted": "#5C6E61", "selection": "#CFE6D5",
  "syntax": { "keyword": "#2E7D5B", "string": "#A0522D", "number": "#7A5C00", "comment": "#8A9A8E", "function": "#2F5DA8", "builtin": "#8B3F8F" } }
TH

# register them, after ycode (they get threads when a scene starts its mock agents)
i=1
for p in acme-shop tern atlas-api quill pixel-notes lumen-docs; do
    sqlite3 "$DB" "insert into projects(name, path, created, sort_order) values('$p', '$H/code/$p', strftime('%s','now'), $i)"
    i=$((i + 1))
done

# ---- the agents: the mocks under the real names ----
shim() { printf '#!/bin/sh\n%bexec "%s" -I "%s" "$@"\n' "${3:-}" "$PY" "$ROOT_REPO/tests/$2" > "$DEMO/bin/$1"; chmod +x "$DEMO/bin/$1"; }
# the models the picker lists: the ones the installed CLI reported (the exported catalog), else these
sqlite3 -readonly "$DB" "select value from ui_state where key='agent_catalog'" |
    "$PY" -I -c 'import json,sys; print(json.dumps(json.load(sys.stdin)["claude-code"]["models"]))' > "$DEMO/claude-models.json" 2>/dev/null ||
    rm -f "$DEMO/claude-models.json"
[ -s "$DEMO/claude-models.json" ] || printf '%s\n' '[{"value":"default","resolvedModel":"claude-sonnet-5-5","displayName":"Default (Sonnet 5.5)","supportsEffort":true,"supportedEffortLevels":["low","medium","high"]},{"value":"opus","resolvedModel":"claude-opus-5-5","displayName":"Opus 5.5","supportsEffort":true,"supportedEffortLevels":["low","medium","high"]},{"value":"haiku","resolvedModel":"claude-haiku-5-5","displayName":"Haiku 5.5","supportsEffort":false}]' > "$DEMO/claude-models.json"

# the scripted turns the scenes start (tools/site/demo-scripts.json), in this language
"$PY" -I - "$ROOT_REPO/tools/site/demo-scripts.json" "$LANG_DEMO" "$DEMO/scripts.json" <<'PYS'
import json, sys
src, lang, out = sys.argv[1:4]
def pick(v):
    if isinstance(v, dict):
        return v[lang] if set(v) == {"zh", "en"} else {k: pick(x) for k, x in v.items()}
    return [pick(x) for x in v] if isinstance(v, list) else v
json.dump(pick(json.load(open(src, encoding="utf-8"))["scripts"]), open(out, "w", encoding="utf-8"), ensure_ascii=False, indent=1)
PYS
shim claude mock_claude.py "export MOCK_CLAUDE_MODELS='$DEMO/claude-models.json'\nexport MOCK_CLAUDE_SCRIPTS='$DEMO/scripts.json'\n"
shim codex mock_codex.py
shim omp mock_omp.py
shim agy mock_agy.py
shim opencode mock_acp.py
ln -s "$(command -v git)" "$DEMO/bin/git"

# the login shell ycode reads its environment from: this HOME's, with only those on PATH
printf 'export PATH="%s"\nexport LANG=%s\n' "$SYSPATH" "$([ "$LANG_DEMO" = en ] && echo en_US.UTF-8 || echo zh_CN.UTF-8)" > "$H/.zshrc"
cp "$H/.zshrc" "$H/.zprofile"

# the launcher: an empty environment plus these, then the binary (default build/ycode) and any VAR=value given
cat > "$DEMO/run" <<RUN
#!/bin/sh
BIN="$ROOT_REPO/build/ycode"
case "\${1:-}" in */*) BIN=\$1; shift ;; esac
exec env -i HOME="$H" USER=demo LOGNAME=demo SHELL=/bin/zsh PATH="$SYSPATH" TMPDIR="$DEMO/tmp/" \\
    LANG=$([ "$LANG_DEMO" = en ] && echo en_US.UTF-8 || echo zh_CN.UTF-8) YCODE_DATA_DIR="$H/.ycode" YCODE_TRASH_DIR="$DEMO/trash" YCODE_IMPORT_HOME="$H" "\$@" "\$BIN"
RUN
chmod +x "$DEMO/run"
mkdir -p "$DEMO/tmp" "$DEMO/trash"
echo "demo-env: ready in $DEMO; start ycode there with $DEMO/run [binary] [VAR=value ...]"
