// SPDX-FileCopyrightText: 2026 airplay-esp32 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tas57xx_cram.h"

#include "board_utils.h"
#include "esp_log.h"
#include "micro_dsp_c.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "tas57xx_cram";

#define CRAM_PAGE_FIRST 0x2C
#define CRAM_FIRST_REG  0x08
/** Bank B mirrors bank A nine pages further up. */
#define CRAM_BANK_B_OFFSET 0x12

// P44-R1: bit 2 keeps adaptive mode on, bit 0 requests the bank swap.
#define CRAM_CTRL_PAGE 0x2C
#define CRAM_CTRL_REG  0x01
#define CRAM_CTRL_SWAP 0x05

#define REG_PAGE 0x00

// Coefficients are signed 1.23 in the top 3 bytes of a 32-bit big-endian word.
#define Q23_ONE 8388607.0 // 0x7FFFFF

bool tas57xx_cram_addr(int word, uint8_t *page, uint8_t *reg) {
  if (word < 0 || word >= TAS57XX_CRAM_WORD_COUNT) {
    return false;
  }
  *page = (uint8_t)(CRAM_PAGE_FIRST + word / TAS57XX_CRAM_WORDS_PER_PAGE);
  *reg = (uint8_t)(CRAM_FIRST_REG +
                   (word % TAS57XX_CRAM_WORDS_PER_PAGE) * sizeof(int32_t));
  return true;
}

void tas57xx_bq_unity(tas57xx_bq_layout_t layout,
                      int32_t out[TAS57XX_BQ_WORDS]) {
  memset(out, 0, TAS57XX_BQ_WORDS * sizeof(out[0]));
  if (layout == TAS57XX_BQ_DEN_FIRST) {
    out[2] = (int32_t)(Q23_ONE / 2.0);
  } else {
    out[0] = (int32_t)Q23_ONE;
  }
}

void tas57xx_bq_unpack(const int32_t c[TAS57XX_BQ_WORDS],
                       tas57xx_bq_layout_t layout, uint32_t sample_rate_hz,
                       tas57xx_bq_t *bq) {
  if (!c || !bq) {
    return;
  }
  double b0, b1, b2, a1, a2;
  if (layout == TAS57XX_BQ_DEN_FIRST) {
    a1 = -2.0 * c[0] / Q23_ONE;
    a2 = -c[1] / Q23_ONE;
    b0 = 2.0 * c[2] / Q23_ONE;
    b1 = 4.0 * c[3] / Q23_ONE;
    b2 = 2.0 * c[4] / Q23_ONE;
  } else {
    b0 = c[0] / Q23_ONE;
    b1 = 2.0 * c[1] / Q23_ONE;
    b2 = c[2] / Q23_ONE;
    a1 = -2.0 * c[3] / Q23_ONE;
    a2 = -c[4] / Q23_ONE;
  }

  memset(bq, 0, sizeof(*bq));
  bq->type = TAS57XX_BQ_CUSTOM;
  bq->coeff[0] = (float)b0;
  bq->coeff[1] = (float)b1;
  bq->coeff[2] = (float)b2;
  bq->coeff[3] = (float)a1;
  bq->coeff[4] = (float)a2;

  /* An untouched slot is a pure gain of one. Left as CUSTOM it would go
   * through the first-order branch below and be reported as a filter at a
   * quarter of the sample rate, which is how most of a flow would look. */
  if (fabs(b0 - 1.0) < 1e-5 && fabs(b1) < 1e-5 && fabs(b2) < 1e-5 &&
      fabs(a1) < 1e-5 && fabs(a2) < 1e-5) {
    bq->type = TAS57XX_BQ_BYPASS;
    bq->subtype = TAS57XX_BQ_SUB_BUTTERWORTH_2;
    bq->freq_hz = 1000.0f;
    bq->q = 0.707f;
    return;
  }

  /* A first-order section has no pole pair to solve for, and putting it
   * through the biquad inversion lands the corner near Nyquist. Crossovers are
   * routinely first order, so this is a common case rather than an edge one. */
  if (fabs(a2) < 1e-5 && fabs(b2) < 1e-5) {
    bq->freq_hz =
        (float)(sample_rate_hz / M_PI * atan((1.0 + a1) / (1.0 - a1)));
    bq->q = 0.0f;
    return;
  }

  const double alpha = (1.0 + a2) != 0.0 ? (1.0 - a2) / (1.0 + a2) : 0.0;
  double cw = (1.0 + a2) != 0.0 ? -a1 / (1.0 + a2) : 1.0;
  if (cw > 1.0) {
    cw = 1.0;
  } else if (cw < -1.0) {
    cw = -1.0;
  }
  const double w0 = acos(cw);
  bq->freq_hz = (float)(w0 * sample_rate_hz / (2.0 * M_PI));
  bq->q = alpha > 1e-9 ? (float)(sin(w0) / (2.0 * alpha)) : 0.0f;
}

/**
 * Design one section with micro-dsp, as {b0, b1, b2, a1, a2} in the standard
 * sign convention. Unity where micro-dsp refuses the settings.
 *
 * Every shape uses micro-dsp's TI TAS57xx profile, the formulas of the
 * manufacturer's tuning software. Bandwidths given in octaves are converted to
 * the Hz that software takes. That software's bass and treble shelf have no Q:
 * at its Q of 0.707 a shelf is designed as those are, and at any other Q as
 * micro-dsp's RBJ shelf.
 */
static micro_dsp_biquad design(const tas57xx_bq_t *bq, double fs) {
  const micro_dsp_biquad unity = {1.0, 0.0, 0.0, 0.0, 0.0};
  if (bq->type == TAS57XX_BQ_CUSTOM) {
    const micro_dsp_biquad c = {bq->coeff[0], bq->coeff[1], bq->coeff[2],
                                bq->coeff[3], bq->coeff[4]};
    return c;
  }

  double f0 = bq->freq_hz;
  if (!(f0 >= 1.0)) {
    f0 = 1.0;
  } else if (f0 > fs * 0.49) {
    f0 = fs * 0.49;
  }
  // Beyond about Q=100 the pole pair stops being distinguishable from the unit
  // circle once rounded to 1.23, so the section rings instead of resolving.
  double q = bq->q > 0.01 ? bq->q : 0.01;
  double gain_db = bq->gain_db;
  if (gain_db < TAS57XX_BQ_GAIN_MIN_DB) {
    gain_db = TAS57XX_BQ_GAIN_MIN_DB;
  } else if (gain_db > TAS57XX_BQ_GAIN_MAX_DB) {
    gain_db = TAS57XX_BQ_GAIN_MAX_DB;
  }

  // The widest band these formulas take: half of it just under 90 degrees,
  // as the driver always kept it. Wider settings are held there rather than
  // refused, so every setting still designs a filter.
  const double half_bw_max = 1.5533; // rad
  const double bw_max = fs * half_bw_max / M_PI;
  const bool low = bq->type == TAS57XX_BQ_LOWPASS;
  micro_dsp_filter_settings s = {.ripple_db = 0.5};
  micro_dsp_filter_type type;
  switch (bq->type) {
  case TAS57XX_BQ_PEAKING:
    type = MICRO_DSP_FILTER_TYPE_EQUALIZER_BY_Q;
    s.gain_db = gain_db;
    s.q = fmin(fmax(q, f0 / bw_max), 100.0);
    break;
  case TAS57XX_BQ_PEAKING_BW:
    type = MICRO_DSP_FILTER_TYPE_EQUALIZER_BY_BANDWIDTH;
    s.gain_db = gain_db;
    s.bandwidth_hz = fmin(micro_dsp_bandwidth_hz_from_octaves(q, f0), bw_max);
    break;
  case TAS57XX_BQ_LOW_SHELF:
  case TAS57XX_BQ_HIGH_SHELF:
    s.gain_db = gain_db;
    if (fabs(q - M_SQRT1_2) < 0.01) {
      // From +-6 dB the frequency is the point 3 dB short of the full gain,
      // below that the half gain point.
      type = bq->type == TAS57XX_BQ_LOW_SHELF
                 ? MICRO_DSP_FILTER_TYPE_BASS_SHELF
                 : MICRO_DSP_FILTER_TYPE_TREBLE_SHELF;
    } else {
      type = bq->type == TAS57XX_BQ_LOW_SHELF
                 ? MICRO_DSP_FILTER_TYPE_LOW_SHELF
                 : MICRO_DSP_FILTER_TYPE_HIGH_SHELF;
      s.q = fmin(q, TAS57XX_BQ_SHELF_Q_MAX);
    }
    break;
  case TAS57XX_BQ_LOWPASS:
  case TAS57XX_BQ_HIGHPASS:
    switch (bq->subtype) {
    case TAS57XX_BQ_SUB_BUTTERWORTH_1:
      type = low ? MICRO_DSP_FILTER_TYPE_BUTTERWORTH_LOW_PASS_1
                 : MICRO_DSP_FILTER_TYPE_BUTTERWORTH_HIGH_PASS_1;
      break;
    case TAS57XX_BQ_SUB_BUTTERWORTH_2:
      type = low ? MICRO_DSP_FILTER_TYPE_BUTTERWORTH_LOW_PASS_2
                 : MICRO_DSP_FILTER_TYPE_BUTTERWORTH_HIGH_PASS_2;
      break;
    case TAS57XX_BQ_SUB_BESSEL_2:
      type = low ? MICRO_DSP_FILTER_TYPE_BESSEL_LOW_PASS_2
                 : MICRO_DSP_FILTER_TYPE_BESSEL_HIGH_PASS_2;
      break;
    case TAS57XX_BQ_SUB_CHEBYSHEV_2:
      // 0.5 dB ripple, the only one the driver offers.
      type = low ? MICRO_DSP_FILTER_TYPE_CHEBYSHEV_LOW_PASS_2
                 : MICRO_DSP_FILTER_TYPE_CHEBYSHEV_HIGH_PASS_2;
      break;
    case TAS57XX_BQ_SUB_LINKWITZ_RILEY_2:
      type = low ? MICRO_DSP_FILTER_TYPE_LINKWITZ_RILEY_LOW_PASS_2
                 : MICRO_DSP_FILTER_TYPE_LINKWITZ_RILEY_HIGH_PASS_2;
      break;
    default:
      type = low ? MICRO_DSP_FILTER_TYPE_VARIABLE_Q_LOW_PASS_2
                 : MICRO_DSP_FILTER_TYPE_VARIABLE_Q_HIGH_PASS_2;
      s.q = fmin(q, 100.0);
      break;
    }
    break;
  case TAS57XX_BQ_BANDPASS:
    // The band is centred on f0, so both edges stay inside 1 Hz to 0.49 fs.
    type = MICRO_DSP_FILTER_TYPE_BAND_PASS;
    s.bandwidth_hz = fmin(f0 / fmin(q, 100.0), 2.0 * (f0 - 1.0));
    s.bandwidth_hz = fmin(s.bandwidth_hz, 2.0 * (fs * 0.49 - f0));
    s.bandwidth_hz = fmax(s.bandwidth_hz, 1.0);
    break;
  case TAS57XX_BQ_NOTCH:
    // The notch is specified by its width in Hz.
    type = MICRO_DSP_FILTER_TYPE_NOTCH;
    s.bandwidth_hz = fmin(fmax(q, f0 / 100.0), bw_max);
    break;
  case TAS57XX_BQ_PHASE_1:
    type = MICRO_DSP_FILTER_TYPE_ALL_PASS_1;
    break;
  case TAS57XX_BQ_PHASE_2:
    type = MICRO_DSP_FILTER_TYPE_ALL_PASS_2;
    s.bandwidth_hz = fmin(micro_dsp_bandwidth_hz_from_octaves(q, f0), bw_max);
    break;
  case TAS57XX_BQ_BYPASS:
  default:
    return unity;
  }

  const micro_dsp_dac_profile *profile = micro_dsp_ti_tas57xx_profile;
  micro_dsp_design_result r =
      micro_dsp_design_biquad(fs, profile, type, f0, &s);
  if (r.ok && bq->type == TAS57XX_BQ_PEAKING) {
    // A peak narrower than an RBJ peak of Q 100 rings once rounded to 1.23
    // (a gain just over 3 dB leaves little 3 dB back), so it becomes that peak.
    const double a2 = r.biquad.a2;
    const double alpha = pow(10.0, gain_db / 40.0) * (1.0 - a2) / (1.0 + a2);
    if (alpha < sin(2.0 * M_PI * f0 / fs) / 200.0) {
      s.q = 100.0;
      r = micro_dsp_design_biquad(fs, micro_dsp_standard_profile,
                                  MICRO_DSP_FILTER_TYPE_PEAKING_EQ, f0, &s);
    }
  }
  return r.ok ? r.biquad : unity;
}

float tas57xx_bq_pack(const tas57xx_bq_t *bq, uint32_t sample_rate_hz,
                      tas57xx_bq_layout_t layout,
                      int32_t out[TAS57XX_BQ_WORDS]) {
  if (bq->type == TAS57XX_BQ_BYPASS) {
    tas57xx_bq_unity(layout, out);
    return 0.0f;
  }

  const micro_dsp_biquad c = design(bq, (double)sample_rate_hz);

  // A boosting section always has b0 > 1, which 1.23 cannot hold. micro-dsp
  // scales the numerator down to fit, and the shortfall is returned so the
  // caller can make it up in the digital volume. The denominator-first slots
  // store the numerator halved, so they have twice the headroom.
  uint8_t bytes[TAS57XX_BQ_WORDS * 4];
  const micro_dsp_pack_result r = micro_dsp_pack_biquad(
      layout == TAS57XX_BQ_DEN_FIRST ? micro_dsp_ti_tas57xx_bass_enhancer_format
                                     : micro_dsp_ti_tas57xx_eq_format,
      &c, MICRO_DSP_A_SIGN_STANDARD, bytes, sizeof(bytes));
  if (!r.ok || r.bytes_written != sizeof(bytes)) {
    // Not finite, a1 or a2 out of range, or unstable once rounded.
    tas57xx_bq_unity(layout, out);
    return 0.0f;
  }
  // 1.23 sits in the top three bytes of each word.
  for (int i = 0; i < TAS57XX_BQ_WORDS; i++) {
    int32_t v = (int32_t)((uint32_t)bytes[4 * i] << 16 |
                          (uint32_t)bytes[4 * i + 1] << 8 | bytes[4 * i + 2]);
    out[i] = v & 0x800000 ? v - 0x1000000 : v;
  }
  return (float)(20.0 * log10(r.numerator_scale));
}

/**
 * Rewrite the bytes a flow image would send for one coefficient word.
 *
 * The image is a run of [reg, len, data...] records ended by 0xFF 0xFF, with
 * page selects encoded as single-byte writes to register 0. Both banks carry a
 * copy, and a flow may write a slot more than once, so every match is patched.
 */
static esp_err_t cram_patch_image(uint8_t *img, size_t size, int word,
                                  int32_t value) {
  uint8_t page, reg;
  if (!tas57xx_cram_addr(word, &page, &reg)) {
    return ESP_ERR_INVALID_ARG;
  }
  int found = 0;
  size_t pos = 0;
  int cur = -1;
  while (pos + 1 < size && !(img[pos] == 0xFF && img[pos + 1] == 0xFF)) {
    const int r = img[pos];
    const int len = img[pos + 1];
    if (pos + 2 + (size_t)len > size) {
      break;
    }
    if (r == REG_PAGE && len == 1) {
      cur = img[pos + 2];
    } else if ((cur == page || cur == page + CRAM_BANK_B_OFFSET) && reg >= r &&
               reg + 4 <= r + len) {
      uint8_t *p = &img[pos + 2 + (reg - r)];
      p[0] = (uint8_t)((value >> 16) & 0xFF);
      p[1] = (uint8_t)((value >> 8) & 0xFF);
      p[2] = (uint8_t)(value & 0xFF);
      found++;
    }
    pos += 2 + (size_t)len;
  }
  return found ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static bool cram_read_word(const uint8_t *img, size_t size, int word,
                           int32_t *out) {
  uint8_t page, reg;
  if (!tas57xx_cram_addr(word, &page, &reg)) {
    return false;
  }
  bool found = false;
  size_t pos = 0;
  int cur = -1;
  while (pos + 1 < size && !(img[pos] == 0xFF && img[pos + 1] == 0xFF)) {
    const int r = img[pos];
    const int len = img[pos + 1];
    if (pos + 2 + (size_t)len > size) {
      break;
    }
    if (r == REG_PAGE && len == 1) {
      cur = img[pos + 2];
    } else if ((cur == page || cur == page + CRAM_BANK_B_OFFSET) && reg >= r &&
               reg + 4 <= r + len) {
      const uint8_t *p = &img[pos + 2 + (reg - r)];
      int32_t v = ((int32_t)p[0] << 16) | ((int32_t)p[1] << 8) | p[2];
      *out = v & 0x800000 ? v - 0x1000000 : v; // 24-bit two's complement
      found = true;
    }
    pos += 2 + (size_t)len;
  }
  return found;
}

esp_err_t tas57xx_cram_read_image(const uint8_t *img, size_t size, int word,
                                  int32_t *out, int count) {
  if (!img || !out || count < 1 || word < 0) {
    return ESP_ERR_INVALID_ARG;
  }
  for (int i = 0; i < count; i++) {
    if (!cram_read_word(img, size, word + i, &out[i])) {
      return ESP_ERR_NOT_FOUND;
    }
  }
  return ESP_OK;
}

static esp_err_t cram_write_i2c(i2c_master_dev_handle_t handle, int word,
                                const int32_t *words, int count) {
  // GCC 14 cannot see through tas57xx_cram_addr() that both are always set.
  uint8_t page = 0, reg = 0;
  const uint8_t page0 = REG_PAGE;
  const uint8_t ctrl_page = CRAM_CTRL_PAGE;
  const uint8_t swap = CRAM_CTRL_SWAP;
  esp_err_t err = ESP_OK;

  for (int bank = 0; bank < 2 && err == ESP_OK; bank++) {
    int i = 0;
    while (i < count && err == ESP_OK) {
      tas57xx_cram_addr(word + i, &page, &reg);
      // A burst may not cross a page boundary; the next page restarts at 0x08.
      int room = TAS57XX_CRAM_WORDS_PER_PAGE -
                 (word + i) % TAS57XX_CRAM_WORDS_PER_PAGE;
      int n = count - i < room ? count - i : room;

      uint8_t buf[TAS57XX_CRAM_WORDS_PER_PAGE * sizeof(int32_t)];
      for (int k = 0; k < n; k++) {
        int32_t v = words[i + k];
        buf[k * 4 + 0] = (uint8_t)((v >> 16) & 0xFF);
        buf[k * 4 + 1] = (uint8_t)((v >> 8) & 0xFF);
        buf[k * 4 + 2] = (uint8_t)(v & 0xFF);
        buf[k * 4 + 3] = 0;
      }

      err = board_i2c_write(handle, REG_PAGE, &page, sizeof(page));
      if (err == ESP_OK) {
        // Bit 7 selects auto-increment, without it every byte lands in `reg`.
        err = board_i2c_write(handle, (uint8_t)(reg | 0x80), buf,
                              (size_t)n * sizeof(int32_t));
      }
      i += n;
    }
    if (bank == 0 && err == ESP_OK) {
      err = board_i2c_write(handle, REG_PAGE, &ctrl_page, sizeof(ctrl_page));
      if (err == ESP_OK) {
        err = board_i2c_write(handle, CRAM_CTRL_REG, &swap, sizeof(swap));
      }
    }
  }

  board_i2c_write(handle, REG_PAGE, &page0, sizeof(page0));
  return err;
}

struct tas57xx_cram_batch {
  int32_t word[TAS57XX_CRAM_WORD_COUNT];
  bool dirty[TAS57XX_CRAM_WORD_COUNT];
};

esp_err_t tas57xx_cram_begin(tas57xx_cram_sink_t *sink) {
  if (!sink || sink->batch) {
    return ESP_ERR_INVALID_STATE;
  }
  sink->batch = calloc(1, sizeof(*sink->batch));
  return sink->batch ? ESP_OK : ESP_ERR_NO_MEM;
}

void tas57xx_cram_abort(tas57xx_cram_sink_t *sink) {
  if (sink) {
    free(sink->batch);
    sink->batch = NULL;
  }
}

/** Send one pass over the staged words, longest burst per page. */
static esp_err_t cram_flush_pass(i2c_master_dev_handle_t handle,
                                 const tas57xx_cram_batch_t *b) {
  esp_err_t err = ESP_OK;
  int w = 0;
  while (w < TAS57XX_CRAM_WORD_COUNT && err == ESP_OK) {
    if (!b->dirty[w]) {
      w++;
      continue;
    }
    int n = 0;
    int room = TAS57XX_CRAM_WORDS_PER_PAGE - w % TAS57XX_CRAM_WORDS_PER_PAGE;
    while (n < room && b->dirty[w + n]) {
      n++;
    }

    uint8_t page = 0, reg = 0;
    tas57xx_cram_addr(w, &page, &reg);
    uint8_t buf[TAS57XX_CRAM_WORDS_PER_PAGE * sizeof(int32_t)];
    for (int k = 0; k < n; k++) {
      int32_t v = b->word[w + k];
      buf[k * 4 + 0] = (uint8_t)((v >> 16) & 0xFF);
      buf[k * 4 + 1] = (uint8_t)((v >> 8) & 0xFF);
      buf[k * 4 + 2] = (uint8_t)(v & 0xFF);
      buf[k * 4 + 3] = 0;
    }
    err = board_i2c_write(handle, REG_PAGE, &page, sizeof(page));
    if (err == ESP_OK) {
      err = board_i2c_write(handle, (uint8_t)(reg | 0x80), buf,
                            (size_t)n * sizeof(int32_t));
    }
    w += n;
  }
  return err;
}

esp_err_t tas57xx_cram_commit(tas57xx_cram_sink_t *sink) {
  if (!sink || !sink->batch) {
    return ESP_ERR_INVALID_STATE;
  }
  tas57xx_cram_batch_t *b = sink->batch;
  esp_err_t err = ESP_OK;

  if (sink->dry_run) {
    free(b);
    sink->batch = NULL;
    return ESP_OK;
  }

  if (sink->image) {
    for (int w = 0; w < TAS57XX_CRAM_WORD_COUNT && err == ESP_OK; w++) {
      if (b->dirty[w]) {
        err = cram_patch_image(sink->image, sink->image_size, w, b->word[w]);
        if (err != ESP_OK) {
          ESP_LOGE(TAG, "word %d not present in flow image", w);
        }
      }
    }
  } else {
    const uint8_t page0 = REG_PAGE;
    const uint8_t ctrl_page = CRAM_CTRL_PAGE;
    const uint8_t swap = CRAM_CTRL_SWAP;
    err = cram_flush_pass(sink->handle, b);
    if (err == ESP_OK) {
      err = board_i2c_write(sink->handle, REG_PAGE, &ctrl_page,
                            sizeof(ctrl_page));
    }
    if (err == ESP_OK) {
      err = board_i2c_write(sink->handle, CRAM_CTRL_REG, &swap, sizeof(swap));
    }
    if (err == ESP_OK) {
      err = cram_flush_pass(sink->handle, b);
    }
    board_i2c_write(sink->handle, REG_PAGE, &page0, sizeof(page0));
  }

  free(b);
  sink->batch = NULL;
  return err;
}

esp_err_t tas57xx_cram_write(const tas57xx_cram_sink_t *sink, int word,
                             const int32_t *words, int count) {
  if (!sink || (!sink->handle && !sink->image && !sink->dry_run) || !words ||
      count <= 0) {
    return ESP_ERR_INVALID_ARG;
  }
  uint8_t page, reg;
  if (!tas57xx_cram_addr(word, &page, &reg) ||
      !tas57xx_cram_addr(word + count - 1, &page, &reg)) {
    ESP_LOGE(TAG, "word range %d..%d outside coefficient RAM", word,
             word + count - 1);
    return ESP_ERR_INVALID_ARG;
  }

  if (sink->batch) {
    for (int i = 0; i < count; i++) {
      sink->batch->word[word + i] = words[i];
      sink->batch->dirty[word + i] = true;
    }
    return ESP_OK;
  }

  if (sink->image) {
    for (int i = 0; i < count; i++) {
      esp_err_t err =
          cram_patch_image(sink->image, sink->image_size, word + i, words[i]);
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "word %d not present in flow image", word + i);
        return err;
      }
    }
    return ESP_OK;
  }

  return cram_write_i2c(sink->handle, word, words, count);
}
