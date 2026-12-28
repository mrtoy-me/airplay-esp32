# airplay-esp32 on micro-dsp

This fork is rbouteiller/airplay-esp32 (`staging` at 8bf3084) with its filter maths done by the micro-dsp library 0.4.0
(MIT licence, https://github.com/micro-dsp/micro-dsp). The TAS58xx driver, the TAS57xx driver and the software EQ use
micro-dsp to design their biquads, to pack them into the fixed point coefficients the DAC's DSP holds, and to search
a filter chain for its peak gain. Everything else is upstream's code, unchanged.

This document describes what the fork changes, what is different when using it, and how it was checked. The rest of the
documentation in this folder is upstream's and still applies.

The fork has two branches. `micro-dsp` is based on upstream's `main`. This one, `micro-dsp-staging`, is based on
upstream's `staging`. [MICRO_DSP_STAGING.md](MICRO_DSP_STAGING.md) says where it comes from and lists what is different
in it.

## 1. Why micro-dsp

micro-dsp designs biquads with the formulas and conventions whose output matches the coefficients of each DAC's
tuning software from the manufacturer. Each DAC has a profile in the library, and each biquad format describes how
that DAC's DSP stores a biquad. The drivers here keep their own settings, limits and user interface, and hand the
maths to one library that is tested on its own.

## 2. What the fork changes

The table lists each file the fork changes and what changes in it.
[CONVERT_AIRPLAY_ESP32_TO_MICRO_DSP.md](CONVERT_AIRPLAY_ESP32_TO_MICRO_DSP.md) explains how the conversion was done, with
the micro-dsp filter type of each filter.

| File | Change |
| --- | --- |
| `main/idf_component.yml`, `dependencies.lock` | micro-dsp 0.4.0 is added as a dependency from the ESP Component Registry ([micro-dsp/micro-dsp](https://components.espressif.com/components/micro-dsp/micro-dsp)); the build downloads it into `managed_components/` |
| `components/dac_tas58xx/tas58xx_biquad.c` | design, packing, unpacking, the fits check and the chain peak call micro-dsp; the clamps, validation and the rate helper stay |
| `components/dac_tas57xx/tas57xx_cram.c` | design and packing call micro-dsp; addressing, unpacking and the write paths stay |
| `components/dac_tas57xx/tas57xx_hf1.c` | HF1's sensing band passes the centre halfway between its edges, as micro-dsp's band pass takes it, so the band keeps the edges set (default 50 to 200 Hz), and reads the edges back from a flow with the inverse of that band pass |
| `main/audio/audio_eq.c` | the software EQ's preamp search calls micro-dsp's peak search, over the same 20 Hz to `f_hi` |
| `data/www/hf.html` | the TAS57xx page's `designBq()` is rewritten with the formulas of micro-dsp's TAS57xx profile, and draws HF1's sensing band with the same centre as the driver, so the page draws what the DAC plays (section 3) |
| `CMakeLists.txt` of `dac_tas58xx`, `dac_tas57xx` and `main` | `micro-dsp__micro-dsp`, the package's name in the build, is added to the components each one requires |
| `tests/micro_dsp/` | the fork's own tests, described in its [README](../tests/micro_dsp/README.md): the TAS57xx page against the driver's designs (in CI), and comparisons of upstream 8bf3084 with this fork |
| `tests/micro_dsp/micro_dsp_lib.py` | downloads the same micro-dsp package from the registry, checks its SHA-256, and builds it with `c++ -std=c++20` for the host tests that compile the designers |
| `run.py` of `tests/audio_eq`, `bq_page`, `tas57xx_bq`, `tas5805m_rate`, `tas58xx_bq` and `tas58xx_peak` | builds the test with micro-dsp, through `micro_dsp_lib.py` |
| `tests/tas58xx_bq/test.c` | the check of half an LSB uses the new scaling |
| `.github/workflows/ci.yml` | also runs on pushes to `micro-dsp`, runs `tests/micro_dsp/hf_page`, and frees disk space on the runner before the lint check |
| `.github/workflows/build.yml` | frees disk space on the runner before each firmware build |
| `README.md`, `docs/getting-started/flashing.md` | a note about the fork, and the address to clone the fork from |

The headers and the other callers of these files are unchanged, so `dac_tas58xx.c`, `tas57xx_hf3.c` and the rest of
the firmware are upstream's. `tas57xx_hf1.c` changes only its sensing band, which it builds from its edges.

## 3. What is different when using the fork

Building, flashing, the web pages, the settings and their limits are the same as upstream. No setting has been added
or removed, and every typical setting still designs a filter. The differences are in the coefficients some filters get.

For each DAC, the table lists each change, how large it is, whether it is likely to be heard, and whether the fork
matches the manufacturer's tuning software more closely than upstream. The audibility column is a guide, not a
listening test: as a rule of thumb, a level change of about 1 dB over a wide band can be heard in a direct comparison,
a few tenths of a dB is at the edge of what careful listening detects, and changes confined to a narrow dip or to
the phase alone are not heard on their own.

### TAS58xx

Upstream's TAS58xx formulas were already those of the manufacturer's tuning software, and micro-dsp's TAS58xx profile
designs every filter type within 4e-8 dB of them in the response (the equalizer by bandwidth within 6e-5 dB). The
changes are in rounding to fixed point and at the edges.

| Change | Size | Likely heard | Closer to the manufacturer's tuning software |
| --- | --- | --- | --- |
| Rounding to 5.27 uses the scaling of the exports of the manufacturer's tuning software, 1.0 = (2^31 - 1) / 16, and keeps the 0 Hz gain of the rounded biquad by adjusting a1 and b1 | about one coefficient in six moves by 1 or 2 LSB (1 LSB is about 7.5e-9) | no | yes: the same scaling as the exports. Using 61 test biquads exported from the manufacturer's tuning software, micro-dsp's coefficients are within 1 LSB of the exports, and each response is within 0.1 dB of the exported biquad's or closer to the exact filter formula result |
| A notch or phase shift above the Nyquist frequency (for example 20 kHz at 32 kHz) designs as unity | that setting only | no | not compared |
| Custom coefficients whose poles are not stable are turned away, with the page's "too much boost" message; a flow's chain that carries one designs that section as unity | unstable sections only | such a section does not settle, so it plays no filter; the fork does not write it | not compared |
| The chain peak used for headroom is searched from 10 Hz, not slightly below | up to 0.12 dB in the headroom figure, with the peak at 10 Hz | no | not applicable |

The TAS58xx driver saves filter settings, not coefficients, so the fork designs filters saved with upstream
firmware again when it starts, and nothing needs to be entered again.

### TAS57xx

micro-dsp's TAS57xx profile gives biquads that match logs of the manufacturer's tuning software for the TAS5754M byte
for byte. The fork uses it for every filter type, converts bandwidths set in octaves to the bandwidth in Hz that the
manufacturer's tuning software takes, and keeps airplay's limits. Six types now give different filters from
upstream's, because upstream used other formulas for them.

| Change | Size | Likely heard | Closer to the manufacturer's tuning software |
| --- | --- | --- | --- |
| EQ by bandwidth: Zolzer's peak filter with a prewarped bandwidth | the same at the centre; about 1 dB on the skirts at +-6 dB; more than 1 dB somewhere in 2487 of 7776 typical settings | possibly, for wide boosts and cuts in a direct comparison | yes: byte for byte |
| Low shelf boost at a Q of 0.707: the frequency moves from +6 dB, to the point 3 dB short of the full gain; upstream moves it from +3 dB | up to 2 dB at +3.1 dB, 0.8 dB at +4.5 dB; from +6 dB, at most 0.03 dB for a shelf up to 1 kHz, and more above that (0.4 dB for a +12 dB shelf at 5 kHz) | possibly, for boosts just above 3 dB | yes: byte for byte, from +3.1 to +12 dB |
| Low shelf cut, and high shelf boost or cut, at a Q of 0.707: the frequency moves from 6 dB in the same way; upstream does not move it | the same below 6 dB; 1.5 dB at 9 dB, 3 dB at 12 dB | yes, for large gains | byte for byte for a low shelf at -6 dB and a high shelf at +6 dB; larger gains not checked |
| Band pass: Mitra's formula, centred between its edges | 0.06 dB at Q 20, 0.75 dB at Q 2, 2.5 dB at Q 1, 6 dB at Q 0.707; a band pass of Q 0.5 or less is held at the widest band the formula takes | yes at Q 1 and below, possibly at Q 2, no for narrow bands | yes: byte for byte |
| Notch: Mitra's formula, the same width | differences near the dip only | no | yes: byte for byte |
| 2nd order phase shift: Mitra's all pass | magnitude flat; the phase differs slightly | no on its own; it can matter where the shifted output sums with another, as in a crossover | yes: byte for byte |

The equalizer by Q, Butterworth, Bessel, Chebyshev, Linkwitz-Riley, variable Q and the 1st order phase shift give the
same filters as upstream, and those match the manufacturer's tuning software.

At a Q of 0.707, the low and high shelf copy the bass and treble shelf of the manufacturer's tuning software, which
have no Q setting. Upstream does this too, but moves the shelf's frequency at different gains, as the table describes.
At any other Q there is no shelf in that software to copy, so the fork and upstream give the same coefficients and the
same sound.

A very narrow EQ band has the same limit as in upstream: a band narrower than upstream's Q of 100 is designed at that Q
instead.

### Sample rates

The fork handles 44.1 kHz and the other sample rates exactly as upstream does: the code that chooses the design rate
is upstream's, unchanged, and micro-dsp designs at whatever rate the driver passes.

- TAS5805M: filters are designed at 88.2 kHz when the input is 44.1 kHz or another multiple of 11,025 Hz, and at
  96 kHz otherwise (`tas5805m_dsp_rate()`).
- TAS5825M, TAS57xx and the software EQ: filters are designed at the input sample rate.
- Each filter is designed once, for the rate in use, so the DAC holds one set of biquads. They are designed again
  when the sample rate changes.
- `tas58xx_bq_fits()` designs a filter at 44.1, 48, 88.2 and 96 kHz only to check that it fits at each rate. It
  stores none of those designs.

The rates are covered by the checks: the comparison with upstream covers 32, 44.1, 48, 88.2 and 96 kHz for the TAS58xx
and 44.1, 48 and 96 kHz for the TAS57xx, and `tests/tas5805m_rate` checks the design rate, the page and their round
trips at every rate. micro-dsp 0.4.0 is itself tested at 32, 44.1, 48, 88.2, 96 and 192 kHz.

### Web pages

Each DAC's web page draws its filter curves with its own JavaScript copy of the filter maths, because the browser
cannot run micro-dsp, which is C++ in the firmware. That copy has to give the same filters as the firmware.

- The TAS57xx page (`data/www/hf.html`): the fork changes five TAS57xx filter types, so the page's `designBq()` is
  rewritten with the formulas of micro-dsp's TAS57xx profile. Without that, the page would draw upstream's filters
  while the DAC plays micro-dsp's. `tests/micro_dsp/hf_page` runs the page's code against the driver over 37,440
  designs, and they agree within 7.2e-6 dB.
- The TAS58xx page (`data/www/bq.html`) is unchanged. micro-dsp gives the same TAS58xx filters as upstream's code,
  so the page already draws what the DAC plays. `tests/bq_page` checks it against the firmware within 2.2e-8 dB.

### Software EQ

The software EQ designs its filters as upstream does. Only the preamp's peak search uses micro-dsp, over the same
range, and the `audio_eq` host test passes with it.

## 4. How it was checked

The fork was checked with micro-dsp 0.4.0:

- The host tests of `ci.yml` pass. Four of them check the filters: `tas58xx_bq` (57,177 checks), `bq_page` (the EQ page
  draws all 6840 designs within 2.2e-8 dB of what the firmware plays), `hf_page` (the TAS57xx page draws what the
  driver designs within 7.2e-6 dB, over 37,440 designs) and `tas57xx_bq` (upstream's 14 captures from the
  manufacturer's tuning software, which the fork's coefficients match exactly).
- `tests/micro_dsp/compare` compares upstream with the fork over 123,690 TAS58xx designs and 216,000 TAS57xx sections,
  and over 804 whole HF1 and HF3 tunings written into the shipped flows. Section 3 describes the differences.
- The `esp32` and `esp32s3` firmware images build. Upstream makes the firmware of every board with one of those chips
  from them.

The fork's version on upstream's `main` was run on a Louder Rover (ESP32, TAS5805M) with micro-dsp 0.4.0. The biquads
of a 1 kHz notch, read back from the DSP while it played, were the same as those computed on a PC, at 44.1 kHz over
AirPlay and at 48 kHz over Sendspin. With micro-dsp 0.3.0, whose design code compiles to the same object code as
0.4.0's, the same check passed at 44.1 kHz for bass and treble shelves, a crossover and a chain of 14 filters too. The
TAS57xx path has been compiled and host tested only.

## 5. Keeping the fork up to date

Upstream changes merge into `micro-dsp` as into any branch. A merge needs care only in the files of section 2; the host
tests and `tests/micro_dsp/compare` show whether the filters still match.

micro-dsp comes from the ESP Component Registry: `main/idf_component.yml` asks for `micro-dsp/micro-dsp: "^0.4.0"` and
`dependencies.lock` holds the exact version. The host tests download the same version once and keep it in `.cache/`. To
move to a newer micro-dsp, update `dependencies.lock` with a build, and set `VERSION` and `SHA256` in
`tests/micro_dsp/micro_dsp_lib.py` to match; the tests stop with a message when the two versions differ.
