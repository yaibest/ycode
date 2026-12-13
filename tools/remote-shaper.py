#!/usr/bin/env python3
"""A link shaper for measuring the remote routes (docs/design/remote/transport.md "指标"): runs a command (the SSH bridge,
or a fake ssh) and moves its standard input and output through a link of a given rate, one-way delay and loss, both
directions apart. Loss on a byte stream is modelled as what TCP makes of it: a lost segment delays what follows by one
retransmission (the round trip), it never drops bytes.

    tools/remote-shaper.py [--rate KBIT] [--delay MS] [--loss PERCENT] [--cut-after S] -- command args...

--cut-after: the link drops (the command's pipes closed) after that many seconds: a reconnect measured. Each direction's
bytes and the time are written to stderr at the end ("shaper: up N bytes, down N bytes, S s")."""
import os
import random
import sys
import threading
import time
import subprocess


def parse():
    a = sys.argv[1:]
    o = {"rate": 1000.0, "delay": 100.0, "loss": 0.0, "cut": 0.0}
    while a and a[0] != "--":
        k = a.pop(0)
        v = float(a.pop(0))
        o[{"--rate": "rate", "--delay": "delay", "--loss": "loss", "--cut-after": "cut"}[k]] = v
    if not a or a[0] != "--":
        sys.exit("usage: remote-shaper.py [--rate KBIT] [--delay MS] [--loss PCT] [--cut-after S] -- command ...")
    return o, a[1:]


class Link:
    """bytes in, out after the delay, no faster than the rate (one direction)"""

    def __init__(self, rate_kbit, delay_ms, loss_pct, out):
        self.bps = rate_kbit * 1000 / 8
        self.delay = delay_ms / 1000
        self.loss = loss_pct / 100
        self.out = out
        self.queue = []          # (due time, bytes)
        self.lock = threading.Condition()
        self.free_at = time.monotonic()   # when the link is free to start the next segment
        self.total = 0
        self.closed = False
        threading.Thread(target=self.pump, daemon=True).start()

    def put(self, data):
        with self.lock:
            now = time.monotonic()
            for i in range(0, len(data), 1400):   # segments
                seg = data[i:i + 1400]
                start = max(now, self.free_at)
                self.free_at = start + len(seg) / self.bps
                due = self.free_at + self.delay
                if self.loss and random.random() < self.loss:
                    due += 2 * self.delay + 0.2   # retransmitted after a round trip (and a timer's slack)
                    self.free_at = max(self.free_at, due - self.delay)   # what follows waits for it (in order)
                self.queue.append((due, seg))
            self.lock.notify()

    def close(self):
        with self.lock:
            self.closed = True
            self.lock.notify()

    def pump(self):
        while True:
            with self.lock:
                while not self.queue and not self.closed:
                    self.lock.wait()
                if not self.queue and self.closed:
                    try:
                        self.out.close()
                    except OSError:
                        pass
                    return
                due, seg = self.queue[0]
                wait = due - time.monotonic()
                if wait > 0:
                    self.lock.wait(wait)
                    continue
                self.queue.pop(0)
            try:
                self.out.write(seg)
                self.out.flush()
                self.total += len(seg)
            except OSError:
                return


def main():
    o, cmd = parse()
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
    up = Link(o["rate"], o["delay"], o["loss"], p.stdin)
    down = Link(o["rate"], o["delay"], o["loss"], os.fdopen(1, "wb", buffering=0))
    t0 = time.monotonic()

    def read_down():
        while True:
            b = p.stdout.read(65536)
            if not b:
                down.close()
                return
            down.put(b)

    threading.Thread(target=read_down, daemon=True).start()
    if o["cut"] > 0:
        threading.Timer(o["cut"], lambda: (p.kill(), os._exit(3))).start()
    stdin = os.fdopen(0, "rb", buffering=0)
    while True:
        b = stdin.read(65536)
        if not b:
            break
        up.put(b)
    up.close()
    p.wait()
    time.sleep(o["delay"] / 1000 + 0.1)
    sys.stderr.write("shaper: up %d bytes, down %d bytes, %.1f s\n" % (up.total, down.total, time.monotonic() - t0))


if __name__ == "__main__":
    main()
