#!/usr/bin/env python3
"""Compare the upstream TAS57xx biquad packing with the micro-dsp one.

Builds upstream's tas57xx_cram.c (commit 8bf3084, from git) with its symbols
prefixed old_, and the current one with micro-dsp, and prints how far the
packed words differ. Run with: python3 tests/micro_dsp/compare/run57.py
"""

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

UPSTREAM = "8bf3084"
SOURCE = "components/dac_tas57xx/tas57xx_cram.c"

with tempfile.TemporaryDirectory(prefix="micro-dsp-compare57-") as temporary:
    build = Path(temporary)
    for name in ("esp_err.h", "esp_log.h", "board_utils.h",
                 "driver/i2c_master.h"):
        shim = build / name
        shim.parent.mkdir(parents=True, exist_ok=True)
        shim.write_text(f'#include "{HERE / "shim57.h"}"\n')
    old = build / "old_tas57xx_cram.c"
    old.write_bytes(subprocess.check_output(
        ["git", "-C", str(ROOT), "show", f"{UPSTREAM}:{SOURCE}"]))
    cc = shlex.split(os.environ.get("CC", "cc"))
    flags = ["-std=gnu11", "-g", "-O1", "-I", str(build),
             "-I", str(ROOT / "components/dac_tas57xx")]
    subprocess.run(cc + flags + ["-c", str(old), "-o", str(build / "old.o")],
                   check=True)
    defined = subprocess.check_output(
        ["nm", "-g", "--defined-only", "-P", str(build / "old.o")], text=True)
    renames = [f"--redefine-sym={line.split()[0]}=old_{line.split()[0]}"
               for line in defined.splitlines() if line.strip()]
    subprocess.run(["objcopy", *renames, str(build / "old.o")], check=True)
    subprocess.run(cc + flags + [
        "-fsanitize=address,undefined", "-Wall", "-Wextra", "-Werror",
        "-I", str(micro_dsp_lib.INCLUDE), str(HERE / "compare57.c"),
        str(ROOT / SOURCE), str(build / "old.o"),
        *micro_dsp_lib.objects(build), "-lm",
        "-o", str(build / "compare")], check=True)
    subprocess.run([str(build / "compare")], check=True)
