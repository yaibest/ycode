#!/bin/bash
# On 102windev, under Git for Windows' bash: one self-test run against the mock agents (as tmp/st.sh on the Mac).
ROOT=/c/Users/visionx/ycode
BIN=$ROOT/build/Debug/ycode.exe
PY=C:/Users/visionx/miniconda3/python.exe
WORK=${WORK:-/c/Users/visionx/stwork}
WWORK=$(cygpath -m "$WORK")
export YCODE_WORKTREES_DIR="$WWORK/worktrees"
if [ "${1:-}" = --fresh ] || [ ! -d "$WORK/data" ]; then
  [ "${1:-}" = --fresh ] && shift
  rm -rf "$WORK" && mkdir -p "$WORK/proj/src" "$WORK/data" "$WORK/shots" "$WORK/trash"
  (cd "$WORK/proj" && printf '# demo\n' > README.md && printf 'int main(void) { return 0; }\n' > src/main.c &&
      git init -q && git add . && git -c user.email=t@t -c user.name=t commit -qm init)
  git -C "$WORK/proj" config user.email t@t && git -C "$WORK/proj" config user.name t
  printf '[{"id":"mock","name":"Mock agent","command":"%s","args":["-I","C:/Users/visionx/ycode/tests/mock_acp.py"]}]' "$PY" > "$WORK/data/agents.json"
fi
env YCODE_AGENT=mock YCODE_SELFTEST="$WWORK/proj" YCODE_DATA_DIR="$WWORK/data" YCODE_TRASH_DIR="$WWORK/trash" YCODE_SHOT_DIR="$WWORK/shots" YCODE_SELFTEST_TIMEOUT=120 "$@" "$BIN" 2>&1
