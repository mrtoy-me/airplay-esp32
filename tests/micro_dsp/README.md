# Tests of the micro-dsp fork

The tests in this folder belong to this fork. The other folders under `tests/` are upstream's tests
(rbouteiller/airplay-esp32), five of which build with micro-dsp through `micro_dsp_lib.py`.

Run them from the root of the repository, on Linux or in WSL, with Python 3, a C compiler and a C++20 compiler.

| Test | What it checks | Run it with |
| --- | --- | --- |
| `hf_page/` | The TAS57xx web page draws the filters the driver designs. It fails when they differ, and runs in CI. It also needs Node.js | `python3 tests/micro_dsp/hf_page/run.py` |
| `compare/run.py` | Upstream's TAS58xx filters against the fork's: designs, the fits check, packing and the peak of a chain | `python3 tests/micro_dsp/compare/run.py` |
| `compare/run57.py` | Upstream's TAS57xx filters against the fork's, from the packed coefficients | `python3 tests/micro_dsp/compare/run57.py` |
| `compare/run_hf.py` | Whole HF1 and HF3 flows with random tunings, written by upstream's code and by the fork's | `python3 tests/micro_dsp/compare/run_hf.py [cases] [seed]` |

The comparisons print how far the two differ, for a person to read. They take upstream's code from commit 35be6fc in
the git history, so they need a full clone, and they also need `nm` and `objcopy` (GNU binutils).

`run_hf.py` writes `cases` random tunings (200 unless given) and one more into each of the four flows: HF1 and HF3, at
44.1 and 48 kHz. That makes 804 in all. The same `seed` (1 unless given) gives the same tunings again.

`micro_dsp_lib.py` downloads the micro-dsp package that `dependencies.lock` names from the ESP Component Registry,
checks its SHA-256, builds it for the tests, and keeps the download in `.cache/`.
