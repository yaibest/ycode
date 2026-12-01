#!/bin/sh
# F10's tests: curl as ycode runs it for a picture from the network, answered from a file (no network).
# The URL is the last argument; one with "missing" in it fails as curl -f would.
for last; do :; done
case "$last" in *missing*) exit 22 ;; esac
cat "$YCODE_FAKE_PNG"
