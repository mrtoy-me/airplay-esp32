// SPDX-FileCopyrightText: 2026 airplay-esp32 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

/**
 * TAS58xx biquad sections, designed and packed by the micro-dsp library.
 *
 * micro-dsp's TI TAS58xx profile gives the coefficients the manufacturer's
 * tuning software writes for the same settings, in double precision, and its
 * TAS58xx format packs them as that software scales 5.27. The clamps below
 * keep every saved setting inside the range each shape was designed for.
 */

#include "tas58xx_biquad.h"

#include <math.h>
#include <string.h>

#include "micro_dsp_c.h"

/* Highest fraction of the sample rate a corner may sit at. */
#define BQ_NYQUIST_MARGIN 0.49

/* Below this the shelves are unity. */
#define BQ_GAIN_EPSILON_DB 1e-4

/* 1.0 in the part's 5.27 words, as micro-dsp packs it: (2^31 - 1) / 16. */
#define BQ_UNIT (2147483647.0 / 16.0)

/* Every rate a chain is designed for: the I2S rates a TAS5825M runs its
 * sections at, and the two a TAS5805M's converter takes them to. */
static const double bq_rates[] = {44100.0, 48000.0, 88200.0, 96000.0};

typedef struct {
  double b0, b1, b2, a1, a2; /* a1/a2 negated, i.e. device convention */
} bq_coeff_t;

static const bq_coeff_t bq_unity = {1.0, 0.0, 0.0, 0.0, 0.0};

static double clampd(double v, double lo, double hi) {
  if (!(v > lo)) { /* also catches NaN */
    return lo;
  }
  return (v > hi) ? hi : v;
}

void tas58xx_bq_init_bypass(tas58xx_bq_t *bq) {
  if (!bq) {
    return;
  }
  memset(bq, 0, sizeof(*bq));
  bq->type = TAS58XX_BQ_BYPASS;
  bq->freq_hz = 1000.0f;
  bq->q = 0.707f;
  bq->bandwidth_hz = 100.0f;
  bq->ripple_db = 0.5f;
  bq->coeff[0] = 1.0f;
}

/* ---------------- micro-dsp ---------------- */

/* One section from micro-dsp's TAS58xx profile, unity if it cannot be
 * designed. micro-dsp holds a1 and a2 with the standard sign. */
static bq_coeff_t bq_micro_dsp(micro_dsp_filter_type type, double freq,
                               double fs, micro_dsp_filter_settings settings) {
  const micro_dsp_design_result r = micro_dsp_design_biquad(
      fs, micro_dsp_ti_tas58xx_profile, type, freq, &settings);
  if (!r.ok) {
    return bq_unity;
  }
  const bq_coeff_t o = {r.biquad.b0, r.biquad.b1, r.biquad.b2, -r.biquad.a1,
                        -r.biquad.a2};
  return o;
}

/* The micro-dsp filter type of a low- or high-pass alignment; false for an
 * unknown one. */
static bool bq_pass_type(int sub, bool highpass, micro_dsp_filter_type *type) {
  switch (sub) {
  case TAS58XX_BQ_SUB_BUTTERWORTH_1:
    *type = highpass ? MICRO_DSP_FILTER_TYPE_BUTTERWORTH_HIGH_PASS_1
                     : MICRO_DSP_FILTER_TYPE_BUTTERWORTH_LOW_PASS_1;
    return true;
  case TAS58XX_BQ_SUB_BUTTERWORTH_2:
    *type = highpass ? MICRO_DSP_FILTER_TYPE_BUTTERWORTH_HIGH_PASS_2
                     : MICRO_DSP_FILTER_TYPE_BUTTERWORTH_LOW_PASS_2;
    return true;
  case TAS58XX_BQ_SUB_BESSEL_2:
    *type = highpass ? MICRO_DSP_FILTER_TYPE_BESSEL_HIGH_PASS_2
                     : MICRO_DSP_FILTER_TYPE_BESSEL_LOW_PASS_2;
    return true;
  case TAS58XX_BQ_SUB_LINKWITZ_RILEY_2:
    *type = highpass ? MICRO_DSP_FILTER_TYPE_LINKWITZ_RILEY_HIGH_PASS_2
                     : MICRO_DSP_FILTER_TYPE_LINKWITZ_RILEY_LOW_PASS_2;
    return true;
  case TAS58XX_BQ_SUB_VARIABLE_Q_2:
    *type = highpass ? MICRO_DSP_FILTER_TYPE_VARIABLE_Q_HIGH_PASS_2
                     : MICRO_DSP_FILTER_TYPE_VARIABLE_Q_LOW_PASS_2;
    return true;
  case TAS58XX_BQ_SUB_CHEBYSHEV_2:
    *type = highpass ? MICRO_DSP_FILTER_TYPE_CHEBYSHEV_HIGH_PASS_2
                     : MICRO_DSP_FILTER_TYPE_CHEBYSHEV_LOW_PASS_2;
    return true;
  default:
    return false;
  }
}

static bq_coeff_t bq_pass(int sub, bool highpass, double freq, double fs,
                          double q, double ripple_db) {
  micro_dsp_filter_type type;
  if (!bq_pass_type(sub, highpass, &type)) {
    return bq_unity;
  }
  const micro_dsp_filter_settings settings = {
      .q = sub == TAS58XX_BQ_SUB_VARIABLE_Q_2 ? q : 0.0,
      .ripple_db = ripple_db};
  return bq_micro_dsp(type, freq, fs, settings);
}

static void bq_store(bq_coeff_t o, double out[5]) {
  out[0] = o.b0;
  out[1] = o.b1;
  out[2] = o.b2;
  out[3] = o.a1;
  out[4] = o.a2;
}

/* ---------------- public entry points ---------------- */

double tas5805m_dsp_rate(double i2s_rate_hz) {
  const long hz = lround(i2s_rate_hz);
  return (hz > 0 && hz % 11025 == 0) ? 88200.0 : 96000.0;
}

void tas58xx_bq_design(const tas58xx_bq_t *bq, double sample_rate_hz,
                       double out[5]) {
  bq_coeff_t o = bq_unity;

  if (!out) {
    return;
  }
  /* Callers pack out[] unconditionally: design unity. */
  if (!bq) {
    bq_store(o, out);
    return;
  }
  const double fs = (sample_rate_hz > 1000.0) ? sample_rate_hz : 48000.0;
  const double f_max = fs * BQ_NYQUIST_MARGIN;
  const double f = clampd((double)bq->freq_hz, 1.0, f_max);
  const double q = clampd((double)bq->q, TAS58XX_BQ_Q_MIN, TAS58XX_BQ_Q_MAX);
  const double gain = clampd((double)bq->gain_db, TAS58XX_BQ_GAIN_MIN_DB,
                             TAS58XX_BQ_GAIN_MAX_DB);
  const double ripple = clampd((double)bq->ripple_db, TAS58XX_BQ_RIPPLE_MIN_DB,
                               TAS58XX_BQ_RIPPLE_MAX_DB);
  /* Keep both band edges inside the audio band, otherwise the geometric
   * mean the band-pass takes goes imaginary. */
  const double bw =
      clampd((double)bq->bandwidth_hz, 1.0, 2.0 * fmin(f - 1.0, f_max - f));

  switch (bq->type) {
  case TAS58XX_BQ_PEAKING_Q:
    o = bq_micro_dsp(MICRO_DSP_FILTER_TYPE_EQUALIZER_BY_Q, f, fs,
                     (micro_dsp_filter_settings){.gain_db = gain, .q = q});
    break;
  case TAS58XX_BQ_PEAKING_BW:
    o = bq_micro_dsp(
        MICRO_DSP_FILTER_TYPE_EQUALIZER_BY_BANDWIDTH, f, fs,
        (micro_dsp_filter_settings){.gain_db = gain, .bandwidth_hz = bw});
    break;
  case TAS58XX_BQ_BASS_SHELF:
  case TAS58XX_BQ_TREBLE_SHELF:
    if (fabs(gain) >= BQ_GAIN_EPSILON_DB) {
      o = bq_micro_dsp(bq->type == TAS58XX_BQ_BASS_SHELF
                           ? MICRO_DSP_FILTER_TYPE_BASS_SHELF
                           : MICRO_DSP_FILTER_TYPE_TREBLE_SHELF,
                       f, fs, (micro_dsp_filter_settings){.gain_db = gain});
    }
    break;
  case TAS58XX_BQ_LOWPASS:
  case TAS58XX_BQ_HIGHPASS:
    o = bq_pass(bq->sub, bq->type == TAS58XX_BQ_HIGHPASS, f, fs, q, ripple);
    break;
  case TAS58XX_BQ_BANDPASS:
    o = bq_micro_dsp(MICRO_DSP_FILTER_TYPE_BAND_PASS, f, fs,
                     (micro_dsp_filter_settings){.bandwidth_hz = bw});
    break;
  case TAS58XX_BQ_NOTCH:
    o = bq_micro_dsp(MICRO_DSP_FILTER_TYPE_NOTCH, f, fs,
                     (micro_dsp_filter_settings){.bandwidth_hz = bw});
    break;
  case TAS58XX_BQ_PHASE_SHIFT:
    o = bq_micro_dsp(MICRO_DSP_FILTER_TYPE_ALL_PASS_2, f, fs,
                     (micro_dsp_filter_settings){.bandwidth_hz = bw});
    break;
  case TAS58XX_BQ_CUSTOM:
    o.b0 = bq->coeff[0];
    o.b1 = bq->coeff[1];
    o.b2 = bq->coeff[2];
    o.a1 = bq->coeff[3];
    o.a2 = bq->coeff[4];
    break;
  case TAS58XX_BQ_BYPASS:
  default:
    break;
  }

  /* A model that produced a non-finite value would otherwise be packed as a
   * saturated coefficient and left running in the chain. */
  if (!isfinite(o.b0) || !isfinite(o.b1) || !isfinite(o.b2) ||
      !isfinite(o.a1) || !isfinite(o.a2)) {
    o = bq_unity;
  }

  /* Polarity is the numerator's sign, so a bypassed slot inverts on its own. */
  if (bq->invert) {
    o.b0 = -o.b0;
    o.b1 = -o.b1;
    o.b2 = -o.b2;
  }

  bq_store(o, out);
}

/* Packs @p c ({b0, b1, b2, -a1, -a2}) with micro-dsp's TAS58xx format. False,
 * with @p out untouched, when a coefficient would not fit 5.27 as designed or
 * the rounded section would not be stable. */
static bool bq_pack_fits(const double c[5],
                         uint8_t out[TAS58XX_BQ_COEFF_BYTES]) {
  const micro_dsp_biquad b = {c[0], c[1], c[2], c[3], c[4]};
  uint8_t bytes[MICRO_DSP_MAX_PACKED_BIQUAD_BYTES];
  const micro_dsp_pack_result r =
      micro_dsp_pack_biquad(micro_dsp_ti_tas58xx_eq_format, &b,
                            MICRO_DSP_A_SIGN_NEGATED, bytes, sizeof(bytes));
  if (!r.ok || r.numerator_scale != 1.0 ||
      r.bytes_written != TAS58XX_BQ_COEFF_BYTES) {
    return false;
  }
  if (out) {
    memcpy(out, bytes, TAS58XX_BQ_COEFF_BYTES);
  }
  return true;
}

bool tas58xx_bq_fits(const tas58xx_bq_t *bq) {
  if (!bq) {
    return false;
  }
  for (size_t i = 0; i < sizeof(bq_rates) / sizeof(bq_rates[0]); i++) {
    double c[5];
    tas58xx_bq_design(bq, bq_rates[i], c);
    if (!bq_pack_fits(c, NULL)) {
      return false;
    }
  }
  return true;
}

void tas58xx_bq_design_chip(const tas58xx_bq_t *bq, double sample_rate_hz,
                            double out[5]) {
  if (!out) {
    return;
  }
  /* Callers pack out[] unconditionally; a null bq designs unity. */
  tas58xx_bq_design(bq, sample_rate_hz, out);
  /* Packed, these would saturate and leave the chain running a different
   * filter altogether. */
  if (bq && !bq_pack_fits(out, NULL)) {
    out[0] = bq->invert ? -1.0 : 1.0;
    out[1] = out[2] = out[3] = out[4] = 0.0;
  }
}

void tas58xx_bq_pack(const double coeff[5],
                     uint8_t out[TAS58XX_BQ_COEFF_BYTES]) {
  if (bq_pack_fits(coeff, out)) {
    return;
  }
  /* Out of range or unstable once rounded: saturate each word, as before. */
  for (int i = 0; i < 5; i++) {
    const double scaled = round(coeff[i] * BQ_UNIT);
    int32_t fixed;
    if (!(scaled > (double)INT32_MIN)) { /* also catches NaN */
      fixed = isnan(scaled) ? 0 : INT32_MIN;
    } else if (scaled >= (double)INT32_MAX) {
      fixed = INT32_MAX;
    } else {
      fixed = (int32_t)scaled;
    }
    out[i * 4 + 0] = (uint8_t)((uint32_t)fixed >> 24);
    out[i * 4 + 1] = (uint8_t)((uint32_t)fixed >> 16);
    out[i * 4 + 2] = (uint8_t)((uint32_t)fixed >> 8);
    out[i * 4 + 3] = (uint8_t)fixed;
  }
}

void tas58xx_bq_unpack(const uint8_t in[TAS58XX_BQ_COEFF_BYTES],
                       tas58xx_bq_t *bq) {
  static const int32_t unity[5] = {1 << 27, 0, 0, 0, 0};

  if (!in || !bq) {
    return;
  }
  tas58xx_bq_init_bypass(bq);

  int32_t fixed[5];
  bool pass_through = true;
  for (int i = 0; i < 5; i++) {
    fixed[i] =
        (int32_t)(((uint32_t)in[i * 4 + 0] << 24) |
                  ((uint32_t)in[i * 4 + 1] << 16) |
                  ((uint32_t)in[i * 4 + 2] << 8) | (uint32_t)in[i * 4 + 3]);
    pass_through = pass_through && fixed[i] == unity[i];
  }
  if (pass_through) {
    return; /* an untouched slot already reads back as bypass */
  }

  bq->type = TAS58XX_BQ_CUSTOM;
  for (int i = 0; i < 5; i++) {
    bq->coeff[i] = (float)((double)fixed[i] / BQ_UNIT);
  }
}

void tas58xx_bq_design_packed(const tas58xx_bq_t *bq, double sample_rate_hz,
                              uint8_t out[TAS58XX_BQ_COEFF_BYTES]) {
  double coeff[5];
  tas58xx_bq_design_chip(bq, sample_rate_hz, coeff);
  tas58xx_bq_pack(coeff, out);
}

float tas58xx_bq_chain_peak_db(const double (*coeff)[5], int count,
                               double sample_rate_hz, float *at_hz) {
  micro_dsp_biquad chain[TAS58XX_BQ_SLOTS];
  if (count > TAS58XX_BQ_SLOTS) {
    count = TAS58XX_BQ_SLOTS;
  }
  for (int i = 0; i < count; i++) {
    /* a1 and a2 are stored negated. */
    chain[i] = (micro_dsp_biquad){coeff[i][0], coeff[i][1], coeff[i][2],
                                  -coeff[i][3], -coeff[i][4]};
  }
  const double top = fmin(20000.0, sample_rate_hz * 0.45);
  const micro_dsp_peak_result r =
      count > 0 ? micro_dsp_search_peak_gain_db(sample_rate_hz, chain,
                                                (size_t)count, 10.0, top, false)
                : (micro_dsp_peak_result){0.0, 10.0, true};
  /* Not ok: an unstable section or an impossible rate, which has no steady
   * response to peak. */
  if (at_hz) {
    *at_hz = r.ok ? (float)r.frequency : 10.0f;
  }
  return r.ok ? (float)r.gain_db : -120.0f;
}

bool tas58xx_bq_validate(const tas58xx_bq_t *bq, const char **why) {
  const char *err = NULL;

  if (!bq) {
    err = "missing filter";
  } else if (bq->type >= TAS58XX_BQ_TYPE_COUNT) {
    err = "unknown filter type";
  } else if ((bq->type == TAS58XX_BQ_LOWPASS ||
              bq->type == TAS58XX_BQ_HIGHPASS) &&
             bq->sub >= TAS58XX_BQ_SUB_COUNT) {
    err = "unknown filter alignment";
  } else if (bq->type == TAS58XX_BQ_CUSTOM) {
    for (int i = 0; i < 5; i++) {
      if (!isfinite(bq->coeff[i]) || fabsf(bq->coeff[i]) >= 16.0f) {
        err = "custom coefficient out of range";
        break;
      }
    }
  } else if (bq->type != TAS58XX_BQ_BYPASS) {
    if (!isfinite(bq->freq_hz) || bq->freq_hz < 1.0f ||
        bq->freq_hz > 30000.0f) {
      err = "frequency out of range";
    } else if (!isfinite(bq->q) || !isfinite(bq->gain_db) ||
               !isfinite(bq->bandwidth_hz) || !isfinite(bq->ripple_db)) {
      err = "filter parameter is not a number";
    }
  }

  if (why) {
    *why = err;
  }
  return err == NULL;
}
