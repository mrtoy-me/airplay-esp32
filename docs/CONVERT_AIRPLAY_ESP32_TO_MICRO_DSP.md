# Summary of how airplay-esp32 was converted to use micro-dsp

This summary describes how the filter calculations of [airplay-esp32](https://github.com/rbouteiller/airplay-esp32) were
moved to [micro-dsp](https://github.com/micro-dsp/micro-dsp) 0.4.0. It can be followed to make the same change in the
original project, or to add micro-dsp to a similar driver.

micro-dsp designs a filter, packs it as the bytes the DSP holds, and finds the peak gain of a set of filters. The
drivers keep everything else: the settings and their limits, the register addresses, the I2C writes and the web pages.
Each function keeps its name and arguments, so the code that calls it is unchanged.

[MICRO_DSP_FORK.md](MICRO_DSP_FORK.md) lists every file changed and what is different to hear.

## 1. Add the library

Add micro-dsp to `main/idf_component.yml`. The build then downloads it from the
[ESP Component Registry](https://components.espressif.com/components/micro-dsp/micro-dsp). It needs ESP-IDF
6.1 or newer.

```yaml
dependencies:
  micro-dsp/micro-dsp: "^0.4.0"
```

Add `micro-dsp__micro-dsp`, its name in the build, to the `CMakeLists.txt` of each component that calls it. Here these
are `dac_tas58xx`, `dac_tas57xx` and `main`.

```cmake
    PRIV_REQUIRES esp_driver_i2c board_utils micro-dsp__micro-dsp
```

## 2. Design and pack a filter

The drivers are written in C, so they include `micro_dsp_c.h`. This example designs an equalizer of +3 dB at 1 kHz with
a Q of 1.4 for a TAS58xx running at 96 kHz, and packs it.

```c
#include "micro_dsp_c.h"

const micro_dsp_filter_settings settings = {.gain_db = 3.0, .q = 1.4};
const micro_dsp_design_result design = micro_dsp_design_biquad(
    96000.0, micro_dsp_ti_tas58xx_profile, MICRO_DSP_FILTER_TYPE_EQUALIZER_BY_Q, 1000.0, &settings);

uint8_t bytes[MICRO_DSP_MAX_PACKED_BIQUAD_BYTES];
const micro_dsp_pack_result packed = micro_dsp_pack_biquad(
    micro_dsp_ti_tas58xx_eq_format, &design.biquad, MICRO_DSP_A_SIGN_STANDARD, bytes, sizeof(bytes));
```

The profile selects the formulas of the DAC's tuning software from the manufacturer, and the
format how its DSP stores a biquad.

| DAC | Profile | Format |
| --- | --- | --- |
| TAS58xx | `micro_dsp_ti_tas58xx_profile` | `micro_dsp_ti_tas58xx_eq_format` |
| TAS57xx | `micro_dsp_ti_tas57xx_profile` | `micro_dsp_ti_tas57xx_eq_format`, or `micro_dsp_ti_tas57xx_bass_enhancer_format` where the driver's layout is `TAS57XX_BQ_DEN_FIRST` |

## 3. TAS58xx filters

These changes are in `components/dac_tas58xx/tas58xx_biquad.c`. The type and sub type names start with `TAS58XX_BQ_`,
and the micro-dsp names with `MICRO_DSP_FILTER_TYPE_`. `*` is `LOW` or `HIGH`.

| Driver's filter | micro-dsp filter type | Settings |
| --- | --- | --- |
| `BYPASS` | no design call: a flat filter | none |
| `PEAKING_Q` | `EQUALIZER_BY_Q` | `gain_db`, `q` |
| `PEAKING_BW` | `EQUALIZER_BY_BANDWIDTH` | `gain_db`, `bandwidth_hz` |
| `BASS_SHELF`, `TREBLE_SHELF` | `BASS_SHELF`, `TREBLE_SHELF` | `gain_db` |
| `LOWPASS`, `HIGHPASS` with `SUB_BUTTERWORTH_1` | `BUTTERWORTH_*_PASS_1` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_BUTTERWORTH_2` | `BUTTERWORTH_*_PASS_2` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_BESSEL_2` | `BESSEL_*_PASS_2` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_LINKWITZ_RILEY_2` | `LINKWITZ_RILEY_*_PASS_2` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_VARIABLE_Q_2` | `VARIABLE_Q_*_PASS_2` | `q` |
| `LOWPASS`, `HIGHPASS` with `SUB_CHEBYSHEV_2` | `CHEBYSHEV_*_PASS_2` | `ripple_db` |
| `BANDPASS` | `BAND_PASS` | `bandwidth_hz` |
| `NOTCH` | `NOTCH` | `bandwidth_hz` |
| `PHASE_SHIFT` | `ALL_PASS_2` | `bandwidth_hz` |
| `CUSTOM` | no design call: the coefficients are packed as entered | none |

- **Invert.** The driver changes the sign of b0, b1 and b2 after the design.
- **Reading back.** `tas58xx_bq_unpack()` divides each word by (2^31 - 1) / 16, the value of 1.0 in micro-dsp's format.
- **Peak gain.** `tas58xx_bq_chain_peak_db()` calls `micro_dsp_search_peak_gain_db()` over the same range as before.

## 4. TAS57xx filters

These changes are in `components/dac_tas57xx/tas57xx_cram.c`. The type and subtype names start with `TAS57XX_BQ_`.

| Driver's filter | micro-dsp filter type | Settings |
| --- | --- | --- |
| `BYPASS` | no design call: a flat filter | none |
| `PEAKING` | `EQUALIZER_BY_Q` | `gain_db`, `q` |
| `PEAKING_BW` | `EQUALIZER_BY_BANDWIDTH` | `gain_db`, `bandwidth_hz` from the octaves entered |
| `LOW_SHELF`, `HIGH_SHELF` at a Q of 0.707 | `BASS_SHELF`, `TREBLE_SHELF` | `gain_db` |
| `LOW_SHELF`, `HIGH_SHELF` at any other Q | `LOW_SHELF`, `HIGH_SHELF` | `gain_db`, `q` |
| `LOWPASS`, `HIGHPASS` with `SUB_BUTTERWORTH_1` | `BUTTERWORTH_*_PASS_1` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_BUTTERWORTH_2` | `BUTTERWORTH_*_PASS_2` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_BESSEL_2` | `BESSEL_*_PASS_2` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_LINKWITZ_RILEY_2` | `LINKWITZ_RILEY_*_PASS_2` | none |
| `LOWPASS`, `HIGHPASS` with `SUB_VARIABLE_Q_2` | `VARIABLE_Q_*_PASS_2` | `q` |
| `LOWPASS`, `HIGHPASS` with `SUB_CHEBYSHEV_2` | `CHEBYSHEV_*_PASS_2` | `ripple_db` = 0.5 |
| `BANDPASS` | `BAND_PASS` | `bandwidth_hz` = frequency / Q |
| `NOTCH` | `NOTCH` | `bandwidth_hz`, as entered |
| `PHASE_1` | `ALL_PASS_1` | none |
| `PHASE_2` | `ALL_PASS_2` | `bandwidth_hz` from the octaves entered |
| `CUSTOM` | no design call: the coefficients are packed as entered | none |

- **Octaves.** `micro_dsp_bandwidth_hz_from_octaves()` converts a bandwidth in octaves to Hz.
- **Coefficient words.** micro-dsp gives 4 bytes for each coefficient. The driver takes the first 3 as its 24 bit word.
- **Very narrow peaks.** An equalizer by Q narrower than an RBJ peak of Q 100 is designed as that peak, with
  `PEAKING_EQ` and `micro_dsp_standard_profile`, so it stays stable once rounded.
- **HybridFlow 1's sensing band.** micro-dsp's band pass is centred halfway between its edges in Hz, so
  `tas57xx_hf1.c` calculates the centre that way from the two edges, and the edges back from a stored filter.

## 5. Software EQ

`main/audio/audio_eq.c` keeps its own filters. Only the search for the preamp's peak gain calls micro-dsp:

```c
const micro_dsp_peak_result r = micro_dsp_search_peak_gain_db(
    fs, s_model->peak_bq[ch], cfg->stages[ch], 20.0, f_hi, false);
```

## 6. TAS57xx web page

`data/www/hf.html` draws each filter with its own JavaScript copy of the formulas. Its `designBq()` was rewritten with
the formulas of micro-dsp's TAS57xx profile, so the curve is that of the filter the DAC plays. The TAS58xx page,
`bq.html`, is unchanged, because the TAS58xx filters are the same with micro-dsp.

## 7. Check the result

`tests/micro_dsp/micro_dsp_lib.py` downloads the same micro-dsp package and builds it for the tests that run on a PC.
[tests/micro_dsp](../tests/micro_dsp/README.md) describes the tests that compare the converted drivers with the
original, and the web page with the driver.
