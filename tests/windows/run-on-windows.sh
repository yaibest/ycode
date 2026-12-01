#!/bin/bash
# On 102windev, under Git for Windows' bash: the whole tests/run.sh against the MSVC build (docs/testing.md).
cd ~/ycode || exit 1
mkdir -p ~/tmp
export TMPDIR=$(cygpath -m ~/tmp)                               # native programs read the work paths
export YCODE_TEST_PYTHON=C:/Users/visionx/miniconda3/python.exe  # (python3 there is the Store's stub)
export PATH="/c/Users/visionx/miniconda3:$PATH"                 # a Python for the lint check (python.exe, before WindowsApps' stand-in)
# the test repositories as on the Mac: Git for Windows turns core.autocrlf on, and the files the tests write with LF would
# all show as changed (README.md beside mock-output.txt): every git the tests run, ycode's too, without it
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=false
export YCODE_TEST_NARROW_SCREEN=1   # its screen is 1024x768: the window is narrower than C's page needs for its panel
tests/run.sh "$(cygpath -m ~/ycode/build/Debug/ycode.exe)" "$@"
