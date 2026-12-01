#!/bin/bash
# On 102windev, under Git for Windows' bash: the whole tests/run.sh against the MSVC build (docs/testing.md).
cd ~/ycode || exit 1
mkdir -p ~/tmp
export TMPDIR=$(cygpath -m ~/tmp)                               # native programs read the work paths
export YCODE_TEST_PYTHON=C:/Users/visionx/miniconda3/python.exe  # (python3 there is the Store's stub)
tests/run.sh "$(cygpath -m ~/ycode/build/Debug/ycode.exe)" "$@"
