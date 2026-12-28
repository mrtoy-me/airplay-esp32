#!/usr/bin/env python3
"""Compare the upstream TAS58xx filter designer with the micro-dsp one.

Builds upstream's tas58xx_biquad.c (commit 8bf3084, from git) with its symbols
prefixed old_, and the current one with micro-dsp, and prints how far they
differ. Run with: python3 tests/micro_dsp/compare/run.py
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

with tempfile.TemporaryDirectory(prefix="micro-dsp-compare-") as temporary:
    build = Path(temporary)
    (build / "esp_err.h").write_text("typedef int esp_err_t;\n")
    old = build / "old_tas58xx_biquad.c"
    old.write_bytes(subprocess.check_output(
        ["git", "-C", str(ROOT), "show",
         UPSTREAM + ":components/dac_tas58xx/tas58xx_biquad.c"]))
    cc = shlex.split(os.environ.get("CC", "cc"))
    flags = ["-std=gnu11", "-g", "-O1", "-I", str(build),
             "-I", str(ROOT / "components/dac_tas58xx")]
    subprocess.run(cc + flags + ["-c", str(old), "-o", str(build / "old.o")],
                   check=True)
    defined = subprocess.check_output(
        ["nm", "-g", "--defined-only", "-P", str(build / "old.o")], text=True)
    renames = [f"--redefine-sym={line.split()[0]}=old_{line.split()[0]}"
               for line in defined.splitlines() if line.strip()]
    subprocess.run(["objcopy", *renames, str(build / "old.o")], check=True)
    subprocess.run(cc + flags + [
        "-fsanitize=address,undefined", "-I", str(micro_dsp_lib.INCLUDE), str(HERE / "compare.c"),
        str(ROOT / "components/dac_tas58xx/tas58xx_biquad.c"),
        str(build / "old.o"), *micro_dsp_lib.objects(build), "-lm",
        "-o", str(build / "compare")], check=True)
    subprocess.run([str(build / "compare")], check=True)
