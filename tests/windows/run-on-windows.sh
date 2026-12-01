#!/bin/bash
# On 102windev, under Git for Windows' bash: the whole tests/run.sh against the MSVC build (docs/testing.md).
cd ~/ycode || exit 1
mkdir -p ~/tmp
export TMPDIR=$(cygpath -m ~/tmp)                               # native programs read the work paths
export YCODE_TEST_PYTHON=C:/Users/visionx/miniconda3/python.exe  # (python3 there is the Store's stub)
# the test repositories as on the Mac: Git for Windows turns core.autocrlf on, and the files the tests write with LF would
# all show as changed (README.md beside mock-output.txt): every git the tests run, ycode's too, without it
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=false
tests/run.sh "$(cygpath -m ~/ycode/build/Debug/ycode.exe)" "$@"
