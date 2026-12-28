#!/usr/bin/env python3
"""Compare whole HF1 and HF3 flows, upstream against the fork.

Builds tests/micro_dsp/compare/hf_flows.c twice: against upstream's
tas57xx_cram.c, tas57xx_hf1.c and tas57xx_hf3.c (commit 35be6fc, from git) and
against the fork's with micro-dsp. Both write the same random tunings into the
shipped flow images. Every biquad the flow code asks for is compared by its
response; every other word must be identical. Each image is then read back
and written again, which must reproduce it. Run with:
python3 tests/micro_dsp/compare/run_hf.py [cases] [seed]
"""

import cmath
import math
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
import micro_dsp_lib  # noqa: E402

UPSTREAM = "35be6fc"
DAC = "components/dac_tas57xx"
FILES = ("tas57xx_cram.c", "tas57xx_cram.h", "tas57xx_hf1.c", "tas57xx_hf1.h",
         "tas57xx_hf3.c", "tas57xx_hf3.h")
CASES = int(sys.argv[1]) if len(sys.argv) > 1 else 200
SEED = sys.argv[2] if len(sys.argv) > 2 else "1"
TYPES = ["bypass", "peaking", "peaking_bw", "low_shelf", "high_shelf",
         "lowpass", "highpass", "bandpass", "notch", "phase_1", "phase_2",
         "custom"]
Q23 = float(1 << 23)


def build(build_dir: Path, src: Path, extra: list[str]) -> str:
    cc = shlex.split(os.environ.get("CC", "cc"))
    flags = ["-std=gnu11", "-O1", "-fsanitize=address,undefined",
             "-I", str(build_dir), "-I", str(src)]
    wrap = "-Wl,--wrap=tas57xx_bq_pack,--wrap=tas57xx_cram_write"
    exe = build_dir / "hf_flows"
    objs = []
    for name in ("tas57xx_cram.c", "tas57xx_hf1.c", "tas57xx_hf3.c",
                 str(HERE / "hf_flows.c")):
        obj = build_dir / (Path(name).stem + ".o")
        subprocess.run(cc + flags + ["-I", str(micro_dsp_lib.INCLUDE), "-c",
                                     str(src / name), "-o", str(obj)],
                       check=True)
        objs.append(str(obj))
    subprocess.run(cc + ["-fsanitize=address,undefined", *objs, *extra, wrap,
                         "-lm", "-o", str(exe)],
                   check=True)
    return subprocess.check_output(
        [str(exe), str(ROOT / "data/hf"), str(CASES), SEED], text=True)


def shims(build_dir: Path) -> None:
    for name in ("esp_err.h", "esp_log.h", "board_utils.h",
                 "driver/i2c_master.h"):
        shim = build_dir / name
        shim.parent.mkdir(parents=True, exist_ok=True)
        shim.write_text(f'#include "{HERE / "shim57.h"}"\n'
                        "#ifndef ESP_ERR_INVALID_VERSION\n"
                        "#define ESP_ERR_INVALID_VERSION 0x10A\n#endif\n")


def parse(log: str) -> dict:
    cases, current = {}, None
    for line in log.splitlines():
        kind, rest = line[0], line[2:]
        if kind == "C":
            current = {"packs": [], "writes": [], "round": None, "diff": ""}
            cases[rest] = current
            current_key = rest
        elif kind == "P":
            req, words, makeup = rest.split(" | ")
            r = req.split()
            current["packs"].append({
                "type": int(r[0]), "sub": int(r[1]), "freq": float(r[2]),
                "q": float(r[3]), "gain": float(r[4]), "fs": int(r[5]),
                "layout": int(r[6]), "words": [int(x) for x in words.split()],
                "makeup": float(makeup)})
        elif kind == "W":
            v = [int(x) for x in rest.split()]
            current["writes"].append((v[0], v[2:]))
        elif kind == "D":
            current["diff"] = rest.strip()
        elif kind == "R":
            current["round"] = rest
        elif kind == "V":
            print(f"{current_key}: written again, the check turns down:{rest}")
        elif kind == "X":
            print(line)
    return cases


def coeffs(words: list[int], layout: int) -> tuple:
    c = [w / Q23 for w in words]
    if layout == 1:
        return 2 * c[2], 4 * c[3], 2 * c[4], -2 * c[0], -c[1]
    return c[0], 2 * c[1], c[2], -2 * c[3], -c[4]


def db(b: tuple, f: float, fs: int) -> float:
    z = cmath.exp(-2j * math.pi * f / fs)
    h = (b[0] + b[1] * z + b[2] * z * z) / (1 + b[3] * z + b[4] * z * z)
    return 20 * math.log10(max(abs(h), 1e-12))


def worst(p_old: dict, p_new: dict) -> float:
    fs = p_old["fs"]
    a, b = coeffs(p_old["words"], p_old["layout"]), coeffs(
        p_new["words"], p_new["layout"])
    w, f = 0.0, 10.0
    while f < fs / 2:
        x = db(a, f, fs) - p_old["makeup"]
        y = db(b, f, fs) - p_new["makeup"]
        if max(x, y) > -40:
            w = max(w, abs(x - y))
        f *= 1.02
    return w


def label(p: dict) -> str:
    name = TYPES[p["type"]]
    if p["type"] in (5, 6):
        name += f"/sub{p['sub']}"
    return name + (" den-first" if p["layout"] == 1 else "")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="micro-dsp-hf-") as temporary:
        up = Path(temporary) / "up"
        fork = Path(temporary) / "fork"
        for d in (up, fork):
            shims(d)
        src_up = up / "src"
        src_up.mkdir()
        for name in FILES:
            (src_up / name).write_bytes(subprocess.check_output(
                ["git", "-C", str(ROOT), "show", f"{UPSTREAM}:{DAC}/{name}"]))
        old = parse(build(up, src_up, []))
        new = parse(build(fork, ROOT / DAC, micro_dsp_lib.objects(fork)))

    problems = 0
    per_type: dict = {}
    other_words: dict = {}
    trips = {"upstream": 0, "fork": 0}
    trip_words: dict = {}
    for key in old:
        o, n = old[key], new[key]
        flow = key.split()[0]
        if len(o["packs"]) != len(n["packs"]) or [
                w for w, _ in o["writes"]] != [w for w, _ in n["writes"]]:
            print(f"{key}: different sequence of writes")
            problems += 1
            continue
        packed = {}
        for po, pn in zip(o["packs"], n["packs"]):
            req_o = (po["type"], po["sub"], po["freq"], po["q"], po["gain"])
            req_n = (pn["type"], pn["sub"], pn["freq"], pn["q"], pn["gain"])
            t = (flow, label(po) + ("" if req_o == req_n else " (request differs)"))
            w = worst(po, pn) if po["words"] != pn["words"] else 0.0
            e = per_type.setdefault(t, [0, 0, 0.0, None])
            e[0] += 1
            e[1] += po["words"] != pn["words"]
            if w > e[2]:
                e[2], e[3] = w, (key, req_o, req_n)
            packed[tuple(pn["words"])] = True
        for (wo, vo), (_, vn) in zip(o["writes"], n["writes"]):
            if vo != vn and not (len(vn) == 5 and tuple(vn) in packed):
                e = other_words.setdefault((flow, wo), [0, None])
                e[0] += 1
                e[1] = (key, vo, vn)
        for name, case in (("upstream", o), ("fork", n)):
            r = case["round"].split()
            if r[0:3] != ["0", "0", "0"] or r[4] != "0":
                print(f"{name} {key}: apply error or not idempotent: {case['round']}")
                problems += 1
            if r[6] != "0":
                trips[name] += 1
                for item in case["diff"].split():
                    word, lsb = item.split(":")
                    e = trip_words.setdefault((name, flow, int(word)), [0, 0])
                    e[0] += 1
                    e[1] = max(e[1], abs(int(lsb)))
    print(f"\n{len(old)} cases, seed {SEED}")
    print("Biquads by type: calls, words differ, worst response difference (dB)")
    for (flow, t), (count, differ, w, where) in sorted(per_type.items()):
        print(f"  {flow} {t:28} {count:6} {differ:6} {w:9.4f}"
              + (f"   worst at {where[0]}: {where[1]} -> {where[2]}" if w > 0.05 else ""))
    print("Other words that differ:", "none" if not other_words else "")
    for (flow, word), (count, where) in sorted(other_words.items()):
        print(f"  {flow} word {word}: {count} cases, e.g. {where}")
        problems += 1
    print(f"Round trips that do not reproduce the image: upstream {trips['upstream']}, "
          f"fork {trips['fork']}")
    for (name, flow, word), (count, lsb) in sorted(trip_words.items()):
        print(f"  {name} {flow} word {word}: {count} cases, up to {lsb} LSB")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
