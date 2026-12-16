#!/usr/bin/env python3
"""Record the Dock and review workflow against a fresh local store. No export or installed agents."""

import argparse
import json
import os
from pathlib import Path
import shlex
import sqlite3
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
PROJECTS = [
    ("Design", "UI"),
    ("API", "API"),
    ("Storefront", "Shop"),
    ("Mobile", "App"),
    ("Docs", "Docs"),
    ("Console", "CLI"),
    ("Platform", "Ops"),
]


def setup(d, binary):
    home = d / "home"
    data = home / ".ycode"
    cache = data / "cache"
    bins = d / "bin"
    projects = home / "Projects"
    tmp = d / "tmp"
    for folder in (bins, cache, projects, tmp):
        folder.mkdir(parents=True)
    (cache / "models.dev.meta").write_text(json.dumps({"fetched_at": int(time.time())}))
    step = {
        "tool": "Bash",
        "ask": True,
        "input": {"command": "npm test -- checkout", "description": "Run the checkout tests"},
        "secs": 0.2,
        "result": "12 tests passed",
    }
    scripts = [
        {
            "match": "color palette",
            "steps": [{"say": "Updated the color tokens. Both themes are ready for review."}],
        },
        {"match": "filters", "steps": [{"say": "Added filters for price, size and color."}]},
        {
            "match": "checkout",
            "steps": [
                {"say": "The coupon field is ready. I’ll run the checkout tests now."},
                step,
                {"say": "All 12 checkout tests passed."},
            ],
        },
        {"match": "guide", "steps": [{"say": "Updated the examples in the API guide."}]},
        {"match": "", "steps": [{"say": "Checking the implementation and related tests."}, {"sleep": 600}]},
    ]

    def en(x):
        if isinstance(x, dict):
            return x["en"] if set(x) == {"en", "zh"} else {k: en(v) for k, v in x.items()}
        return [en(v) for v in x] if isinstance(x, list) else x

    library = {
        s["id"]: en(s) for s in json.loads(Path(__file__).with_name("demo-scripts.json").read_text())["scripts"]
    }
    coupon = library["coupon"]
    # Reuse the website's file edits, with the same test command as in the Dock.
    approval = next(s for s in coupon["steps"] if s.get("tool") == "Bash" and s.get("ask"))
    approval.update(step)
    reply = next(s for s in reversed(coupon["steps"]) if "say" in s)
    reply["say"] = (
        "All 12 checkout tests passed.\n\n"
        "- Added the coupon field above the order total.\n"
        "- Validated each code with the existing `/api/coupons` endpoint.\n"
        "- Covered discounts, empty codes and cent rounding in three new tests."
    )
    note = library["annotate"]
    note["match"] = "If the code is blank"
    scripts[:0] = [note, coupon]
    (d / "scripts.json").write_text(json.dumps(scripts))
    for name, mock in [("claude", "claude"), ("codex", "codex"), ("opencode", "acp")]:
        path = bins / name
        path.write_text(
            "#!/bin/sh\nexec "
            + shlex.join([sys.executable, "-I", str(ROOT / "tests" / ("mock_" + mock + ".py"))])
            + ' "$@"\n'
        )
        path.chmod(0o755)
    env = dict(
        HOME=str(home),
        USER="demo",
        LOGNAME="demo",
        SHELL="/bin/zsh",
        TMPDIR=str(tmp) + "/",
        PATH=str(bins) + ":/usr/bin:/bin:/usr/sbin:/sbin",
        LANG="en_US.UTF-8",
        YCODE_LANG="en-US",
        YCODE_DATA_DIR=str(data),
        YCODE_IMPORT_HOME=str(home),
        YCODE_DARK="1",
        YCODE_WINDOW="960x640",
        YCODE_SELFTEST=str(projects / "Design"),
        CUI_RENDERER="software",
        CUI_SCALE="1",
        MOCK_CLAUDE_SCRIPTS=str(d / "scripts.json"),
        MOCK_CLAUDE_MODELS=json.dumps(
            [dict(value="default", displayName="Default", resolvedModel="claude-sonnet-5-5")]
        ),
    )
    for f in (".zshrc", ".zprofile"):
        (home / f).write_text("export PATH=" + shlex.quote(env["PATH"]) + "\nPS1='Storefront % '\n")
    for name, _ in PROJECTS:
        folder = projects / name
        folder.mkdir()
        (folder / "README.md").write_text("# " + name + "\n")
        if name == "Storefront":
            src = folder / "src/checkout"
            src.mkdir(parents=True)
            (folder / "src/api").mkdir()
            (folder / "src/api/client.ts").write_text(
                "export const api = { coupons: (code: string) => fetch(`/api/coupons/${code}`).then(r => r.json()) };\n"
            )
            (src / "Summary.tsx").write_text(
                'import { useTotal } from "./useTotal";\n\nexport function Summary({ cart }: { cart: Cart }) {\n  const total = useTotal(cart);\n  return <Total value={total} />;\n}\n'
            )
        for command in [
            ["init", "-qb", "main"],
            ["add", "."],
            ["-c", "user.name=Demo", "-c", "user.email=demo@example.org", "commit", "-qm", "Initial commit"],
        ]:
            subprocess.run(["git", *command], cwd=folder, env=env, check=True)
    subprocess.run([binary], env=dict(env, YCODE_SCENE="promo-init"), cwd=d, timeout=35, check=True)
    with sqlite3.connect(data / "state.sqlite") as db:
        for i, (name, label) in enumerate(PROJECTS):
            db.execute(
                "insert into projects(name,path,created,sort_order,icon) values(?,?,?,?,?)",
                (name, str(projects / name), int(time.time()), i, "=" + label),
            )
    return env


def record(binary, env, d, scene, scale, fps):
    fifo = d / "frames"
    os.mkfifo(fifo)
    env.update(YCODE_RECORD=str(fifo), YCODE_RECORD_FPS=str(fps), YCODE_RECORD_WAIT="1")
    log = d / "record.log"
    with log.open("w") as stream, subprocess.Popen([binary], env=env, cwd=d, stderr=stream) as app:
        try:
            size = d / "frames.size"
            deadline = time.monotonic() + 80
            while not size.exists():
                if app.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError("Did not get the first frame")
                time.sleep(0.05)
            w, h, rate = map(int, size.read_text().split())
            print("Recording", w, h, rate, flush=True)
            vw, vh = map(int, env["YCODE_WINDOW"].split("x"))
            if (w, h, rate) != (vw * scale, vh * scale, fps):
                raise RuntimeError("The window was resized. Check the renderer and CUI_SCALE.")
            # Read the renderer directly and keep RGB text edges at full chroma resolution.
            ffmpeg = [
                "ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-s", f"{w}x{h}",
                "-r", str(fps), "-pixel_format", "rgba", "-i", str(fifo), "-an",
                "-c:v", "libx264rgb", "-pix_fmt", "rgb24", "-preset", "ultrafast",
                "-qp", "0", "-threads", "4", str(d / (scene + ".mkv")),
            ]
            subprocess.run(ffmpeg, check=True, timeout=420)
            if app.wait(timeout=10):
                raise RuntimeError("YCode failed during recording")
        finally:
            if app.poll() is None:
                app.terminate()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bin", type=Path, default=ROOT / "build-promo/ycode")
    ap.add_argument("--out", type=Path, help="Defaults to tmp/promo/<scene>")
    ap.add_argument("--scale", type=int, choices=range(1, 5), help="Defaults to 4 for dock, 3 for work")
    ap.add_argument("--fps", type=int, choices=[30, 60], default=60)
    ap.add_argument("--scene", choices=["dock", "work"], default="dock")
    ap.add_argument("--shots", action="store_true", help="Only capture stills")
    args = ap.parse_args()
    scene = args.scene
    scale = args.scale or (4 if scene == "dock" else 3)
    out = (args.out or ROOT / "tmp/promo" / (scene + ("-shots" if args.shots else ""))).resolve()
    out.mkdir(parents=True, exist_ok=True)
    binary = args.bin.resolve()
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        d = Path(tmp)
        env = setup(d, binary)
        env.update(YCODE_SCENE="promo-" + scene, CUI_SCALE=str(scale), YCODE_SHOT_DIR=str(d))
        if scene == "work":
            env["YCODE_WINDOW"] = "1440x900"
        log = d / "record.log"
        try:
            if args.shots:
                with log.open("w") as stream:
                    subprocess.run([binary], env=env, cwd=d, stderr=stream, timeout=100, check=True)
            else:
                record(binary, env, d, scene, scale, args.fps)
            lines = log.read_text().splitlines()
            events = {
                k: int(v) for line in lines if line.startswith("scene: shot ") for k, v in [line.split()[-2:]]
            }
            last = "day" if scene == "work" else "done"
            if last not in events or "scene: done" not in lines or any("scene: missed" in line for line in lines):
                raise RuntimeError("Incomplete scene. See " + str(out / "record.log"))
            shots = [d / (name + ".png") for name in events]
            if not all(f.is_file() and f.stat().st_size for f in shots):
                raise RuntimeError("Missing screenshot. See " + str(out / "record.log"))
            if not args.shots:
                commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
                w, h, fps = map(int, (d / "frames.size").read_text().split())
                take = dict(commit=commit, width=w, height=h, fps=fps, scale=scale, events=events)
                (d / "take.json").write_text(json.dumps(take, indent=2) + "\n")
                shots.extend([d / (scene + ".mkv"), d / "take.json"])
            for f in shots:
                f.replace(out / f.name)
            print(out, list(events) if args.shots else events)
        finally:
            if log.exists():
                log.replace(out / "record.log")


if __name__ == "__main__":
    main()
