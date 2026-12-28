"""Build micro-dsp for the host tests that compile the filter designers.

The tests compile C with ``CC``; micro-dsp is C++20, so its sources are
compiled here with ``CXX`` and linked into the test with the C++ runtime.

The source is the package the firmware uses, from the ESP Component Registry.
It is downloaded once and kept in ``.cache/``, so the tests need no ESP-IDF.
"""

import hashlib
import io
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[2]
VERSION = "0.4.0"
SHA256 = "6f62111c752a4edb98936fcfa379cd25f901a0efd2ee005556a4d3b01c479926"
URL = ("https://components-file.espressif.com/components/micro-dsp/micro-dsp/"
       f"{VERSION}/micro-dsp__micro-dsp-v{VERSION}.zip")


def package() -> Path:
    """Return the folder of the micro-dsp package, downloading it if needed."""
    lock = (ROOT / "dependencies.lock").read_text(encoding="utf-8")
    locked = re.search(r"^  micro-dsp/micro-dsp:\n(?:    .*\n)*?    version: (\S+)",
                       lock, re.M)
    if not locked or locked[1] != VERSION:
        raise SystemExit(
            f"The tests use micro-dsp {VERSION}, but dependencies.lock has "
            f"{locked[1] if locked else 'none'}: update VERSION and SHA256 in "
            f"{Path(__file__).name}")
    folder = ROOT / ".cache" / f"micro-dsp-{VERSION}-{SHA256[:12]}"
    if not folder.is_dir():
        with urllib.request.urlopen(URL, timeout=60) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != SHA256:
            raise SystemExit(f"{URL} does not have the expected SHA-256")
        folder.parent.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=folder.parent) as tmp:
            new = Path(tmp) / "package"
            with zipfile.ZipFile(io.BytesIO(data)) as archive:
                archive.extractall(new)
            try:
                new.rename(folder)
            except OSError:  # another test put it there first
                if not folder.is_dir():
                    raise
    return folder


LIB = package()
INCLUDE = LIB / "include"
SOURCES = ("micro_dsp.cpp", "micro_dsp_response.cpp", "micro_dsp_formats.cpp",
           "micro_dsp_c.cpp")


def objects(build: Path) -> list[str]:
    """Compile micro-dsp into ``build`` and return what to link."""
    out = []
    for name in SOURCES:
        obj = build / (name + ".o")
        subprocess.run(shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++20", "-Wall", "-Wextra", "-Werror", "-g", "-O1",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
            "-I", str(INCLUDE), "-c", str(LIB / "src" / name), "-o", str(obj),
        ], check=True)
        out.append(str(obj))
    return out + ["-lstdc++"]
