#!/bin/bash
# On 102windev, under Git for Windows' bash: one self-test run against the mock agents (as tmp/st.sh on the Mac).
ROOT=/c/Users/visionx/ycode
BIN=$ROOT/build/Debug/ycode.exe
PY=C:/Users/visionx/miniconda3/python.exe
WORK=${WORK:-/c/Users/visionx/stwork}
WWORK=$(cygpath -m "$WORK")
# the test repositories as on the Mac: Git for Windows turns core.autocrlf on, and the files the tests write with LF would
# all show as changed (README.md beside mock-output.txt): every git the tests run, ycode's too, without it
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=false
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
