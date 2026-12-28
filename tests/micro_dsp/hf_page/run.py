#!/usr/bin/env python3
"""Check the /hf page's filter curves against the TAS57xx driver's designs.

Run with: python3 tests/micro_dsp/hf_page/run.py (needs Node.js)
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

with tempfile.TemporaryDirectory(prefix="hf-page-") as temporary:
    build = Path(temporary)
    for name in ("esp_err.h", "esp_log.h", "board_utils.h",
                 "driver/i2c_master.h"):
        shim = build / name
        shim.parent.mkdir(parents=True, exist_ok=True)
        shim.write_text(f'#include "{HERE.parent / "compare" / "shim57.h"}"\n')
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=gnu11", "-g", "-O1", "-fsanitize=address,undefined",
        "-I", str(build), "-I", str(ROOT / "components/dac_tas57xx"),
        "-I", str(micro_dsp_lib.INCLUDE), str(HERE / "designs.c"),
        *micro_dsp_lib.objects(build), "-lm", "-o", str(build / "designs"),
    ], check=True)
    designs = subprocess.run([str(build / "designs")], check=True,
                             capture_output=True).stdout
    subprocess.run(["node", str(HERE / "page.js"),
                    str(ROOT / "data/www/hf.html")], input=designs, check=True)
