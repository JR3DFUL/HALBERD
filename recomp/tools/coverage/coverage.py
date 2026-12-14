#!/usr/bin/env python3
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Coverage harness for halberd-recomp: boot, reach a target, play it for a
while, and record what happened.

    coverage.py list                       # targets and what each one does
    coverage.py run stage-1-1 minigame-hop # run some targets
    coverage.py all                        # every target, in order
    coverage.py run --group stages         # one group (stages, bosses, menus, ...)

For each target it

  * makes a fresh data directory with a save written by ../make_save.py
    (file 1 complete, i.e. what the game's own debug completion leaves);
  * starts the game under Xvfb (it starts one on $COVERAGE_DISPLAY, default
    :91, unless one is running) with HALBERD_STATS=60 and a
    KIRBY_INPUT_SCRIPT that navigates by waiting on game variables (named
    after the decomp's symbols, resolved from the decomp ELF) instead of
    fixed frame counts, and HALBERD_WARP for stages;
  * records the window at 2 fps (ffmpeg x11grab);
  * classifies the run: "ok", "crash" (signal or unexpected exit code),
    "nav-timeout" (exit 4: a wait step gave up, the target was not reached),
    "hang" (the graphics task counter did not move for HANG_SECONDS of game
    time, or the process printed nothing for WATCHDOG_SECONDS), "exit-hang"
    (the same, but after the script's QUIT: the process did not exit);
    thread backtraces of a hung process go to hang_bt.txt (gdb);
  * writes <out>/<target>/{run.log,video.mp4,sheet.png,result.json} and a
    summary table, <out>/summary.md.

The contact sheets are for a human to LOOK AT: a run that exits cleanly can
still be garbage on screen. Nothing here judges pixels.

Environment: COVERAGE_OUT (default /tmp/halberd-coverage), COVERAGE_DISPLAY,
HALBERD_BIN (default recomp/build/halberd-recomp), KIRBY_ROM (default
<decomp>/baserom.us.z64), KIRBY64_DECOMP (default ../kirby64_decomp next to
the HALBERD checkout), COVERAGE_ELF (default recomp/gen/kirby.us.elf, else
<decomp>/build/kirby.us.elf).

The ROM, the video and the frames are game material: keep them out of git.
"""

import argparse
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
RECOMP = os.path.normpath(os.path.join(HERE, "..", ".."))
HALBERD = os.path.normpath(os.path.join(RECOMP, ".."))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(RECOMP, "tools"))

import elfsyms  # noqa: E402
import make_save  # noqa: E402
from targets import TARGETS, GROUPS, STAGES, add_area_targets  # noqa: E402

HANG_SECONDS = 30       # gfx task counter flat this long (game time) = hang
STALL_SECONDS = 8       # ... this long = reported stall (lavapipe compiles)
WATCHDOG_SECONDS = 120  # no output at all for this long (wall) = hang
WINDOW = (960, 720, 160, 152)  # w, h, x, y of the game window on 1280x1024


def decomp_dir():
    return os.environ.get("KIRBY64_DECOMP", os.path.join(HALBERD, "..", "kirby64_decomp"))


def elf_path():
    p = os.environ.get("COVERAGE_ELF")
    if p:
        return p
    for cand in (os.path.join(RECOMP, "gen", "kirby.us.elf"), os.path.join(decomp_dir(), "build", "kirby.us.elf")):
        if os.path.exists(cand):
            return cand
    sys.exit("coverage: no decomp ELF for symbols (set COVERAGE_ELF)")


_SYMS = None


def resolve(script):
    """Replace {symbol} and {symbol+off} with the decomp address in hex."""
    global _SYMS
    if _SYMS is None:
        _SYMS = elfsyms.read_symbols(elf_path())

    def sub(m):
        name, off = m.group(1), m.group(2)
        if name not in _SYMS:
            raise KeyError("unknown decomp symbol %s" % name)
        return "0x%08X" % (_SYMS[name] + (int(off, 0) if off else 0))
    return re.sub(r"\{([A-Za-z_][A-Za-z0-9_]*)([+-]0x[0-9A-Fa-f]+|[+-][0-9]+)?\}", sub, script)


def area_counts():
    """Areas per stage from the stage table D_800D1F98 (src/ovl2/ovl2_2.c:
    D_800D1F98[world * 12 + stage] -> rows of 9 words, one per area, ended by
    a row whose first word is 0)."""
    import struct
    elf = elf_path()
    syms = elfsyms.read_symbols(elf)
    out = []
    for w, n in enumerate(STAGES):
        row = []
        for s in range(n):
            p, = struct.unpack(">I", elfsyms.read_bytes(elf, syms["D_800D1F98"] + 4 * (w * 12 + s), 4))
            k = 0
            while struct.unpack(">I", elfsyms.read_bytes(elf, p + k * 0x24, 4))[0] != 0:
                k += 1
            row.append(k)
        out.append(row)
    return out


def ensure_display(display):
    lock = "/tmp/.X%s-lock" % display.lstrip(":")
    if os.path.exists(lock):
        return None
    xvfb = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x1024x24"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(50):
        if os.path.exists(lock):
            break
        time.sleep(0.1)
    return xvfb


def contact_sheet(video, out_png, every=2.0, cols=6, thumb=(240, 180)):
    """One frame every `every` seconds of video, tiled 6 wide and labelled
    with the video time (ffmpeg only, no Python imaging dependency)."""
    try:
        dur = float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of",
                                    "csv=p=0", video], capture_output=True, text=True).stdout.strip())
    except ValueError:
        return 0
    n = max(1, int(dur // every))
    rows = (n + cols - 1) // cols
    label = "drawtext=text='%{pts\\:gmtime\\:0\\:%M\\\\\\:%S}':x=4:y=4:fontcolor=yellow:fontsize=14:box=1:boxcolor=black@0.6"
    vf = "fps=1/%g,scale=%d:%d,%s,tile=%dx%d" % (every, thumb[0], thumb[1], label, cols, rows)
    r = subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", video, "-vf", vf, "-frames:v", "1", out_png])
    return n if r.returncode == 0 else 0


def describe_save(path):
    """World/stage/percent of each file in the EEPROM image after the run."""
    try:
        img = open(path, "rb").read()
    except OSError:
        return None
    out = []
    for off in make_save.FILE_OFFSETS:
        f = img[off:off + make_save.FILE_SIZE]
        level = make_save.u32(f, make_save.O_LEVEL)
        if level == make_save.INIT_MAGIC:
            out.append("empty")
        else:
            out.append("w%d s%d %d%%" % (make_save.u32(f, make_save.O_WORLD), level, f[make_save.O_PERCENT]))
    return out


def dump_threads(pid, path):
    """Backtraces of every thread of a hung game, for root-causing."""
    try:
        with open(path, "w") as fh:
            subprocess.run(["gdb", "-p", str(pid), "-batch", "-ex", "thread apply all bt 12"],
                           stdout=fh, stderr=subprocess.STDOUT, timeout=120)
    except (OSError, subprocess.TimeoutExpired):
        pass


STATS_RE = re.compile(r"\[halberd\] frame (\d+): gfx tasks (\d+)")
MARK_RE = re.compile(r"\[halberd\] script: mark (\S+) at frame (\d+)")
PEEK_RE = re.compile(r"\[halberd\] script: peek (0x[0-9A-F]+) = (0x[0-9A-F]+) at frame (\d+)")


def run_target(name, out_root, binary, rom, display, keep_video=True):
    t = TARGETS[name]
    out = os.path.join(out_root, name)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "data", "saves"))
    save = os.path.join(out, "data", "saves", "kirby64.n64.us.1.0.bin")
    make_save.main([save, "--force"] + t.get("save_args", []))

    script = resolve(t["script"])
    env = dict(os.environ)
    env.update({
        "DISPLAY": display,
        # SDL's "disk" driver: it exercises the real 480-frame callback path
        # (dummy once crashed here, COVERAGE.md finding 1, since fixed). The
        # disk file is deleted after the run unless COVERAGE_KEEP_AUDIO is set.
        "SDL_AUDIODRIVER": env.get("SDL_AUDIODRIVER", "disk"),
        "SDL_DISKAUDIOFILE": env.get("SDL_DISKAUDIOFILE", os.path.join(out, "audio-f32le-48k.raw")),
        "VK_ICD_FILENAMES": env.get("VK_ICD_FILENAMES", "/usr/share/vulkan/icd.d/lvp_icd.json"),
        "HALBERD_STATS": "60",
        "KIRBY_INPUT_SCRIPT": script,
    })
    env.pop("HALBERD_WARP", None)
    env.update(t.get("env", {}))
    limit = t.get("max_frames", 60 * 60 * 6)
    cmd = ["nice", binary, "--data-dir", os.path.join(out, "data"), "--quit-after-frames", str(limit), rom]
    with open(os.path.join(out, "cmd.txt"), "w") as fh:
        fh.write("KIRBY_INPUT_SCRIPT='%s' %s\n" % (script, " ".join(
            "%s=%s" % kv for kv in t.get("env", {}).items())))
        fh.write(" ".join(cmd) + "\n")

    video = os.path.join(out, "video.mp4")
    log_path = os.path.join(out, "run.log")
    w, h, x, y = WINDOW
    t0 = time.time()
    game = subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    ff = subprocess.Popen(["nice", "ffmpeg", "-loglevel", "error", "-y", "-f", "x11grab", "-draw_mouse", "0", "-framerate", "2",
                           "-video_size", "1280x1024", "-i", display, "-vf",
                           "crop=%d:%d:%d:%d,scale=480:360" % (w, h, x, y),
                           "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", video],
                          stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    marks, peeks, stats = {}, [], []
    last_gfx, last_gfx_frame, longest_flat, flat_at = -1, 0, 0, None
    hang = None
    last_out = time.time()
    import selectors
    sel = selectors.DefaultSelector()
    sel.register(game.stdout, selectors.EVENT_READ)
    with open(log_path, "w") as log:
        while True:
            ready = sel.select(timeout=5)
            if ready:
                line = game.stdout.readline()
                if not line:
                    break
                last_out = time.time()
                log.write(line)
                m = STATS_RE.search(line)
                if m:
                    frame, gfx = int(m.group(1)), int(m.group(2))
                    stats.append((frame, gfx, round(time.time() - t0, 1)))
                    if gfx != last_gfx:
                        last_gfx, last_gfx_frame = gfx, frame
                    else:
                        flat = (frame - last_gfx_frame) / 60.0
                        if flat > longest_flat:
                            longest_flat, flat_at = flat, last_gfx_frame
                        if flat >= HANG_SECONDS and hang is None:
                            hang = "gfx task counter flat for %ds of game time from frame %d" % (flat, last_gfx_frame)
                            log.write("[coverage] HANG: %s\n" % hang)
                            dump_threads(game.pid, os.path.join(out, "hang_bt.txt"))
                            game.kill()
                m = MARK_RE.search(line)
                if m:
                    marks[m.group(1)] = (int(m.group(2)), round(time.time() - t0, 1))
                m = PEEK_RE.search(line)
                if m:
                    peeks.append((m.group(1), m.group(2), int(m.group(3))))
            elif time.time() - last_out > WATCHDOG_SECONDS:
                hang = hang or "no output for %ds (wall)" % WATCHDOG_SECONDS
                log.write("[coverage] HANG: %s\n" % hang)
                dump_threads(game.pid, os.path.join(out, "hang_bt.txt"))
                game.kill()
                break
            if game.poll() is not None and not ready:
                break
        rest = game.stdout.read()
        if rest:
            log.write(rest)
    rc = game.wait()
    wall = time.time() - t0
    ff.send_signal(signal.SIGINT)
    try:
        ff.wait(timeout=20)
    except subprocess.TimeoutExpired:
        ff.kill()

    log_text = open(log_path).read()
    if hang and "[halberd] quitting (exit code" in log_text.split("[coverage] HANG")[0]:
        # The game ran to the script's QUIT; the process then failed to exit
        # (runtime/renderer teardown). Not a game hang, still a defect.
        status = "exit-hang"
    elif hang:
        status = "hang"
    elif "[halberd] runtime teardown timed out" in log_text:
        # Same defect, cut short by halberd-recomp's own teardown watchdog
        # (src/main.cpp arm_teardown_guard): the exit code is right but the
        # process took the watchdog's 10 s to end.
        status = "exit-hang"
    elif rc == 0:
        status = "ok"
    elif rc == 4:
        status = "nav-timeout"
    else:
        status = "crash"
    last_frame = stats[-1][0] if stats else 0
    reached = "target" in marks
    seconds_in_target = round((last_frame - marks["target"][0]) / 60.0, 1) if reached else 0
    # How long the game stayed in the target's game states: from the target
    # mark to the first gGameState peek outside t["state"] (or the last peek).
    left_at = None
    if reached and t.get("state"):
        gs = "0x%08X" % _SYMS["gGameState"]
        tf = marks["target"][0]
        in_frames = 0
        for addr, val, frame in peeks:
            if addr != gs or frame < tf:
                continue
            if int(val, 16) in t["state"]:
                in_frames = frame - tf
            else:
                left_at = (frame, int(val, 16))
                break
        if "done" in marks:  # the script waited for the target to finish by itself
            in_frames = max(in_frames, marks["done"][0] - tf)
        seconds_in_target = round(in_frames / 60.0, 1)
    result = {
        "target": name,
        "description": t["desc"],
        "status": status,
        "exit_code": rc,
        "signal": -rc if rc < 0 else None,
        "hang": hang,
        "reached": reached,
        "target_frame": marks.get("target", (None,))[0],
        "seconds_in_target": seconds_in_target,
        "game_seconds": round(last_frame / 60.0, 1),
        "wall_seconds": round(wall, 1),
        "longest_gfx_stall_s": round(longest_flat, 1),
        "longest_gfx_stall_from_frame": flat_at,
        "marks": marks,
        "peeks": peeks,
        "gfx_tasks": stats[-1][1] if stats else 0,
        "left_target": left_at,
        "save": describe_save(save),
        "quit_reason": (re.findall(r"\[halberd\] quitting \(exit code \d+\): (.*)", log_text) or [None])[-1],
    }
    n = contact_sheet(video, os.path.join(out, "sheet.png"), every=t.get("sheet_every", 2.0)) \
        if os.path.exists(video) else 0
    result["sheet_frames"] = n
    with open(os.path.join(out, "result.json"), "w") as fh:
        json.dump(result, fh, indent=1)
    if not keep_video and os.path.exists(video):
        os.remove(video)
    # librecomp keeps a copy of the ROM in each data directory (32 MiB a run).
    for f in os.listdir(os.path.join(out, "data")):
        if f.endswith(".z64"):
            os.remove(os.path.join(out, "data", f))
    audio = os.path.join(out, "audio-f32le-48k.raw")
    if os.path.exists(audio) and not os.environ.get("COVERAGE_KEEP_AUDIO"):
        os.remove(audio)
    print("[coverage] %-18s %-11s reached=%s in-target=%5.1fs game=%5.1fs wall=%5.1fs stall=%4.1fs rc=%s%s%s" % (
        name, status, "yes" if reached else "NO", seconds_in_target, result["game_seconds"], wall,
        longest_flat, rc, " left at frame %d (state %d)" % left_at if left_at else "",
        " " + hang if hang else ""), flush=True)
    return result


def overview(out_root, names, frames=6, per_image=12, thumb=(200, 150)):
    """Contact sheets across targets: one row per target, `frames` stills
    spread over the time the target was running (from its !target mark to
    the end of the video), labelled with the target name and verdict.
    Writes <out>/overview-NN.png; returns their paths."""
    rows = []
    tmp = os.path.join(out_root, ".overview")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    for name in names:
        d = os.path.join(out_root, name)
        video, res = os.path.join(d, "video.mp4"), os.path.join(d, "result.json")
        if not (os.path.exists(video) and os.path.exists(res)):
            continue
        r = json.load(open(res))
        try:
            dur = float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of",
                                        "csv=p=0", video], capture_output=True, text=True).stdout.strip())
        except ValueError:
            continue
        start = r["marks"]["target"][1] if r.get("marks", {}).get("target") else 0.0
        start = min(start, max(0.0, dur - 1.0))
        stills = []
        for i in range(frames):
            ts = start + (dur - start) * (i + 0.5) / frames
            png = os.path.join(tmp, "%s-%d.png" % (name, i))
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-ss", "%.2f" % ts, "-i", video, "-frames:v", "1",
                            "-vf", "scale=%d:%d" % thumb, png])
            if os.path.exists(png):
                stills.append(png)
        if not stills:
            continue
        label = "%s  %s  %ss" % (name, r["status"] if r["reached"] else r["status"] + ",NOT REACHED",
                                 r["seconds_in_target"])
        row = os.path.join(tmp, "%s-row.png" % name)
        inputs = sum((["-i", p] for p in stills), [])
        n = len(stills)
        fc = "%shstack=inputs=%d,pad=iw:ih+16:0:16:black,drawtext=text='%s':x=4:y=2:fontcolor=yellow:fontsize=13[o]" % (
            "".join("[%d]" % i for i in range(n)), n, label.replace(":", "\\:")) if n > 1 else \
            "[0]pad=iw:ih+16:0:16:black,drawtext=text='%s':x=4:y=2:fontcolor=yellow:fontsize=13[o]" % label
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y"] + inputs + ["-filter_complex", fc, "-map", "[o]", row])
        if os.path.exists(row):
            rows.append(row)
    out = []
    for k in range(0, len(rows), per_image):
        chunk = rows[k:k + per_image]
        png = os.path.join(out_root, "overview-%02d.png" % (k // per_image))
        inputs = sum((["-i", p] for p in chunk), [])
        if len(chunk) > 1:
            fc = "%svstack=inputs=%d[o]" % ("".join("[%d]" % i for i in range(len(chunk))), len(chunk))
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y"] + inputs + ["-filter_complex", fc, "-map", "[o]", png])
        else:
            shutil.copy(chunk[0], png)
        out.append(png)
    shutil.rmtree(tmp, ignore_errors=True)
    return out


def write_summary(out_root):
    rows = []
    for name in TARGETS:
        p = os.path.join(out_root, name, "result.json")
        if os.path.exists(p):
            rows.append(json.load(open(p)))
    with open(os.path.join(out_root, "summary.md"), "w") as fh:
        fh.write("| target | status | reached | s in target | left target (frame, state) | game s | wall s "
                 "| longest gfx stall s | rc |\n")
        fh.write("|---|---|---|---|---|---|---|---|---|\n")
        for r in rows:
            fh.write("| %s | %s | %s | %s | %s | %s | %s | %s | %s |\n" % (
                r["target"], r["status"], "yes" if r["reached"] else "no", r["seconds_in_target"],
                "%d, %d" % tuple(r["left_target"]) if r.get("left_target") else "-",
                r["game_seconds"], r["wall_seconds"], r["longest_gfx_stall_s"], r["exit_code"]))
    return rows


def main():
    ap = argparse.ArgumentParser(description="halberd-recomp coverage harness")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    r = sub.add_parser("run")
    r.add_argument("targets", nargs="*")
    r.add_argument("--group", action="append", choices=sorted(GROUPS + ["areas"]), default=[])
    r.add_argument("--no-video", action="store_true", help="delete video.mp4 after making the sheet")
    a = sub.add_parser("all", help="every target except the areas group (run that with --group areas)")
    a.add_argument("--no-video", action="store_true")
    rp = sub.add_parser("report", help="Markdown table of the results in $COVERAGE_OUT (for COVERAGE.md)")
    rp.add_argument("--group", action="append", default=[])
    o = sub.add_parser("overview", help="one image per 12 targets: a row of stills from each target's run")
    o.add_argument("targets", nargs="*")
    o.add_argument("--group", action="append", default=[])
    s = sub.add_parser("script", help="print the resolved KIRBY_INPUT_SCRIPT of a target")
    s.add_argument("target")
    args = ap.parse_args()
    add_area_targets(area_counts())

    if args.cmd == "list":
        for name, t in TARGETS.items():
            print("%-22s %-8s %s" % (name, t["group"], t["desc"]))
        return 0
    if args.cmd == "script":
        print(resolve(TARGETS[args.target]["script"]))
        print(TARGETS[args.target].get("env", {}))
        return 0

    if args.cmd == "report":
        out_root = os.environ.get("COVERAGE_OUT", "/tmp/halberd-coverage")
        print("| target | what | reached | s in target | verdict | longest gfx stall (s) |")
        print("|---|---|---|---|---|---|")
        for n, t in TARGETS.items():
            if args.group and t["group"] not in args.group:
                continue
            p = os.path.join(out_root, n, "result.json")
            if not os.path.exists(p):
                continue
            r = json.load(open(p))
            print("| %s | %s | %s | %s | %s | %s |" % (n, t["desc"], "yes" if r["reached"] else "**no**",
                                                    r["seconds_in_target"], r["status"], r["longest_gfx_stall_s"]))
        return 0
    if args.cmd == "overview":
        out_root = os.environ.get("COVERAGE_OUT", "/tmp/halberd-coverage")
        names = list(args.targets) + [n for n, t in TARGETS.items() if t["group"] in args.group]
        for p in overview(out_root, names or list(TARGETS)):
            print(p)
        return 0
    names = [n for n, t in TARGETS.items() if t["group"] != "areas"] if args.cmd == "all" else list(args.targets)
    if args.cmd == "run" and args.group:
        names += [n for n, t in TARGETS.items() if t["group"] in args.group]
    unknown = [n for n in names if n not in TARGETS]
    if unknown or not names:
        sys.exit("coverage: unknown or no targets: %s (see `coverage.py list`)" % " ".join(unknown))

    out_root = os.environ.get("COVERAGE_OUT", "/tmp/halberd-coverage")
    binary = os.environ.get("HALBERD_BIN", os.path.join(RECOMP, "build", "halberd-recomp"))
    rom = os.environ.get("KIRBY_ROM", os.path.join(decomp_dir(), "baserom.us.z64"))
    display = os.environ.get("COVERAGE_DISPLAY", ":91")
    os.makedirs(out_root, exist_ok=True)
    xvfb = ensure_display(display)
    try:
        for n in names:
            run_target(n, out_root, binary, rom, display, keep_video=not args.no_video)
    finally:
        if xvfb is not None:
            xvfb.terminate()
    rows = write_summary(out_root)
    bad = [r for r in rows if r["target"] in names and (r["status"] != "ok" or not r["reached"])]
    print("[coverage] %d/%d ok and reached; summary in %s" % (len(names) - len(bad), len(names),
                                                            os.path.join(out_root, "summary.md")))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
