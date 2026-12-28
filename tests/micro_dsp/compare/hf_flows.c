/* Writes HF1 and HF3 tunings into the shipped flow images and logs every
 * biquad the flow code asks for and every word it writes, then reads each
 * image back and writes it again. Built once against upstream's sources and
 * once against the fork's; run_hf.py compares the two logs. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tas57xx_hf1.h"
#include "tas57xx_hf3.h"

esp_err_t board_i2c_write(i2c_master_dev_handle_t dev, uint8_t reg,
                          const uint8_t *data, size_t len) {
  (void)dev;
  (void)reg;
  (void)data;
  (void)len;
  return ESP_OK;
}

static int s_log = 1;

float __real_tas57xx_bq_pack(const tas57xx_bq_t *bq, uint32_t fs,
                             tas57xx_bq_layout_t layout, int32_t out[5]);
float __wrap_tas57xx_bq_pack(const tas57xx_bq_t *bq, uint32_t fs,
                             tas57xx_bq_layout_t layout, int32_t out[5]) {
  float makeup = __real_tas57xx_bq_pack(bq, fs, layout, out);
  if (s_log) {
    printf("P %d %d %.9g %.9g %.9g %u %d | %d %d %d %d %d | %.9g\n", bq->type,
           bq->subtype, bq->freq_hz, bq->q, bq->gain_db, fs, layout, out[0],
           out[1], out[2], out[3], out[4], makeup);
  }
  return makeup;
}

esp_err_t __real_tas57xx_cram_write(const tas57xx_cram_sink_t *sink, int word,
                                    const int32_t *words, int count);
esp_err_t __wrap_tas57xx_cram_write(const tas57xx_cram_sink_t *sink, int word,
                                    const int32_t *words, int count) {
  if (s_log) {
    printf("W %d %d", word, count);
    for (int i = 0; i < count; i++) {
      printf(" %d", words[i]);
    }
    printf("\n");
  }
  return __real_tas57xx_cram_write(sink, word, words, count);
}

static unsigned long long s_seed = 1;
static double rnd(void) {
  s_seed = s_seed * 6364136223846793005ULL + 1442695040888963407ULL;
  return (double)(s_seed >> 11) / 9007199254740992.0;
}
static float range(double lo, double hi) {
  return (float)(lo + (hi - lo) * rnd());
}
static float logrange(double lo, double hi) {
  return (float)exp(log(lo) + (log(hi) - log(lo)) * rnd());
}

static void random_bq(tas57xx_bq_t *bq) {
  memset(bq, 0, sizeof(*bq));
  bq->type = (tas57xx_bq_type_t)(rnd() * TAS57XX_BQ_CUSTOM);
  bq->freq_hz = logrange(20.0, 16000.0);
  bq->gain_db = range(-12.0, 12.0);
  switch (bq->type) {
  case TAS57XX_BQ_PEAKING:
  case TAS57XX_BQ_BANDPASS:
    bq->q = logrange(0.3, 10.0);
    break;
  case TAS57XX_BQ_PEAKING_BW:
  case TAS57XX_BQ_PHASE_2:
    bq->q = logrange(0.1, 3.0);
    break;
  case TAS57XX_BQ_LOW_SHELF:
  case TAS57XX_BQ_HIGH_SHELF:
    bq->q = range(0.3, 1.0);
    break;
  case TAS57XX_BQ_LOWPASS:
  case TAS57XX_BQ_HIGHPASS:
    bq->subtype = (tas57xx_bq_subtype_t)(rnd() * TAS57XX_BQ_SUB_MAX);
    bq->q = range(0.5, 2.0);
    break;
  case TAS57XX_BQ_NOTCH:
    bq->q = range(5.0, bq->freq_hz / 2.0);
    break;
  default:
    bq->q = 0.707f;
    break;
  }
}

static void random_cross(tas57xx_bq_t *low, tas57xx_bq_t *high, float f) {
  static const tas57xx_bq_subtype_t subs[] = {
      TAS57XX_BQ_SUB_LINKWITZ_RILEY_2, TAS57XX_BQ_SUB_BUTTERWORTH_2,
      TAS57XX_BQ_SUB_VARIABLE_Q_2, TAS57XX_BQ_SUB_BUTTERWORTH_1};
  tas57xx_bq_subtype_t s = subs[(int)(rnd() * 4)];
  low->type = TAS57XX_BQ_LOWPASS;
  high->type = TAS57XX_BQ_HIGHPASS;
  low->subtype = high->subtype = s;
  low->freq_hz = high->freq_hz = f;
  low->q = high->q = range(0.5, 1.0);
}

static float random_hpf(void) {
  float f = range(TAS57XX_HF1_PBE_HPF_MIN_HZ, TAS57XX_HF1_PBE_HPF_MAX_HZ);
  return rnd() < 0.5 ? roundf(f) : roundf(f * 10.0f) / 10.0f;
}

static void random_sense(float *lo, float *hi) {
  *lo = rnd() < 0.5 ? roundf(logrange(20.0, 400.0)) : logrange(20.0, 400.0);
  *hi = *lo * range(1.5, 8.0);
  if (rnd() < 0.5) {
    *hi = roundf(*hi);
  }
}

static uint8_t *load(const char *path, size_t *size) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    perror(path);
    exit(2);
  }
  fseek(f, 0, SEEK_END);
  *size = (size_t)ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *b = malloc(*size);
  if (fread(b, 1, *size, f) != *size) {
    exit(2);
  }
  fclose(f);
  return b;
}

static int differing(const uint8_t *a, const uint8_t *b, size_t n) {
  int d = 0;
  for (size_t i = 0; i < n; i++) {
    d += a[i] != b[i];
  }
  return d;
}

static void hf1_case(const uint8_t *base, size_t size, uint32_t fs, int n) {
  tas57xx_hf1_config_t cfg;
  tas57xx_hf1_defaults(&cfg);
  cfg.sample_rate_hz = fs;
  if (n > 0) {
    for (int tries = 0;; tries++) {
      tas57xx_hf1_defaults(&cfg);
      cfg.sample_rate_hz = fs;
      for (int i = 0; i < TAS57XX_HF1_EQ_BANDS; i++) {
        random_bq(&cfg.eq[i]);
      }
      for (int i = 0; i < TAS57XX_HF1_DBE_EQ_BANDS; i++) {
        random_bq(&cfg.dbe_high[i]);
        random_bq(&cfg.dbe_low[i]);
      }
      cfg.pbe.hpf_hz = random_hpf();
      cfg.pbe.harmonic = (int)(rnd() * 101);
      cfg.pbe.effect = 1 + (int)(rnd() * 5);
      cfg.pbe_enabled = rnd() < 0.7;
      random_sense(&cfg.sense_lower_hz, &cfg.sense_upper_hz);
      float f1 = logrange(100.0, 600.0), f2 = logrange(2000.0, 8000.0);
      random_cross(&cfg.drc_cross[TAS57XX_HF1_DRC_CROSS_LOW],
                   &cfg.drc_cross[TAS57XX_HF1_DRC_CROSS_MID_B], f1);
      random_cross(&cfg.drc_cross[TAS57XX_HF1_DRC_CROSS_MID_A],
                   &cfg.drc_cross[TAS57XX_HF1_DRC_CROSS_HIGH], f2);
      if (tas57xx_hf1_validate(&cfg) == ESP_OK) {
        break;
      }
      if (tries > 1000) {
        printf("X hf1 %u %d no valid config\n", fs, n);
        return;
      }
    }
  }
  printf("C hf1 %u %d\n", fs, n);
  uint8_t *a = malloc(size), *b = malloc(size), *c = malloc(size);
  memcpy(a, base, size);
  tas57xx_cram_sink_t sa = {.image = a, .image_size = size};
  esp_err_t e1 = tas57xx_hf1_apply(&sa, &cfg);

  s_log = 0;
  /* The saved-tuning check: the same tuning written over its own image. */
  memcpy(c, a, size);
  tas57xx_cram_sink_t sc = {.image = c, .image_size = size};
  esp_err_t e3 = tas57xx_hf1_apply(&sc, &cfg);
  int idem = differing(a, c, size);

  /* Read back, then write what was read over a fresh image. */
  tas57xx_hf1_config_t back;
  tas57xx_hf1_read(a, size, fs, &back);
  /* The page gets the ratios to four decimals (web_server.c, hf1_add_float),
   * which keeps a ratio of 5 read back as 5.0000005 inside the range. */
  for (int i = 0; i < TAS57XX_HF1_DRC_REGIONS; i++) {
    back.drc_region[i].ratio = roundf(back.drc_region[i].ratio * 1e4f) / 1e4f;
  }
  memcpy(b, base, size);
  tas57xx_cram_sink_t sb = {.image = b, .image_size = size};
  esp_err_t e2 = tas57xx_hf1_apply(&sb, &back);
  if (e2 != ESP_OK) {
    /* Which part of what was read back does the check turn down. */
    printf("V");
#define TRY(field)                                  \
  do {                                              \
    tas57xx_hf1_config_t t = cfg;                   \
    memcpy(&t.field, &back.field, sizeof(t.field)); \
    if (tas57xx_hf1_validate(&t) != ESP_OK) {       \
      printf(" " #field);                           \
    }                                               \
  } while (0)
    TRY(eq);
    TRY(pbe);
    TRY(dbe_high);
    TRY(dbe_low);
    TRY(dbe_lower_db);
    TRY(dbe_upper_db);
    TRY(sense_lower_hz);
    TRY(sense_upper_hz);
    TRY(sense_window_ms);
    TRY(drc_cross);
    TRY(drc_mix);
    TRY(drc_timing);
    TRY(drc_region);
    TRY(drc_thresh1_db);
    TRY(drc_thresh2_db);
    TRY(smooth_clip_db);
    TRY(fine_volume_db);
#undef TRY
    for (int i = 0; i < TAS57XX_HF1_EQ_BANDS; i++) {
      tas57xx_hf1_config_t t = cfg;
      t.eq[i] = back.eq[i];
      if (tas57xx_hf1_validate(&t) != ESP_OK) {
        printf(" eq%d(type %d f %.6g q %.6g from type %d f %.6g q %.6g)", i,
               back.eq[i].type, back.eq[i].freq_hz, back.eq[i].q,
               cfg.eq[i].type, cfg.eq[i].freq_hz, cfg.eq[i].q);
      }
    }
    printf("\n");
  }
  int trip = differing(a, b, size);
  int32_t wa[256], wb[256];
  printf("D");
  for (int w = 0; w < 256; w++) {
    if (tas57xx_cram_read_image(a, size, w, &wa[w], 1) == ESP_OK &&
        tas57xx_cram_read_image(b, size, w, &wb[w], 1) == ESP_OK &&
        wa[w] != wb[w]) {
      printf(" %d:%d", w, wb[w] - wa[w]);
    }
  }
  printf("\n");
  s_log = 1;
  printf("R %d %d %d idem %d trip %d hpf %.3f %.3f eff %d %d harm %d %d "
         "pbe %d %d sense %.3f %.3f %.3f %.3f dbe %.3f %.3f %.3f %.3f\n",
         e1, e2, e3, idem, trip, cfg.pbe.hpf_hz, back.pbe.hpf_hz,
         cfg.pbe.effect, back.pbe.effect, cfg.pbe.harmonic, back.pbe.harmonic,
         cfg.pbe_enabled, back.pbe_enabled, cfg.sense_lower_hz,
         cfg.sense_upper_hz, back.sense_lower_hz, back.sense_upper_hz,
         cfg.dbe_lower_db, cfg.dbe_upper_db, back.dbe_lower_db,
         back.dbe_upper_db);
  free(a);
  free(b);
  free(c);
}

static void hf3_case(const uint8_t *base, size_t size, uint32_t fs, int n) {
  tas57xx_hf3_config_t cfg;
  tas57xx_hf3_defaults(&cfg);
  cfg.sample_rate_hz = fs;
  if (n > 0) {
    for (int tries = 0;; tries++) {
      tas57xx_hf3_defaults(&cfg);
      cfg.sample_rate_hz = fs;
      for (int w = 0; w < TAS57XX_HF3_WAYS; w++) {
        for (int i = 0; i < TAS57XX_HF3_EQ_BANDS; i++) {
          random_bq(&cfg.eq[w][i]);
        }
      }
      random_cross(&cfg.crossover[TAS57XX_HF3_WAY_LOW],
                   &cfg.crossover[TAS57XX_HF3_WAY_HIGH],
                   logrange(200.0, 4000.0));
      for (int i = 0; i < TAS57XX_HF3_DBE_HL_BANDS; i++) {
        random_bq(&cfg.dbe_high[i]);
      }
      for (int i = 0; i < TAS57XX_HF3_DBE_LL_BANDS; i++) {
        random_bq(&cfg.dbe_low[i]);
      }
      cfg.pbe.hpf_hz = random_hpf();
      cfg.pbe.harmonic = (int)(rnd() * 101);
      cfg.pbe.effect = 1 + (int)(rnd() * 5);
      cfg.pbe_enabled = rnd() < 0.7;
      random_sense(&cfg.sense_lower_hz, &cfg.sense_upper_hz);
      random_cross(&cfg.drc_split_low, &cfg.drc_split_high,
                   logrange(1000.0, 8000.0));
      if (rnd() < 0.5) {
        cfg.drc_split_high.freq_hz =
            cfg.drc_split_low.freq_hz * range(1.2, 3.0);
      }
      if (tas57xx_hf3_validate(&cfg) == ESP_OK) {
        break;
      }
      if (tries > 1000) {
        printf("X hf3 %u %d no valid config\n", fs, n);
        return;
      }
    }
  }
  printf("C hf3 %u %d\n", fs, n);
  uint8_t *a = malloc(size), *b = malloc(size), *c = malloc(size);
  memcpy(a, base, size);
  tas57xx_cram_sink_t sa = {.image = a, .image_size = size};
  esp_err_t e1 = tas57xx_hf3_apply(&sa, &cfg);

  s_log = 0;
  memcpy(c, a, size);
  tas57xx_cram_sink_t sc = {.image = c, .image_size = size};
  esp_err_t e3 = tas57xx_hf3_apply(&sc, &cfg);
  int idem = differing(a, c, size);

  tas57xx_hf3_config_t back;
  tas57xx_hf3_read(a, size, fs, &back);
  /* The page gets the ratios to four decimals (web_server.c, hf1_add_float),
   * which keeps a ratio of 5 read back as 5.0000005 inside the range. */
  for (int i = 0; i < TAS57XX_HF3_DRC_REGIONS; i++) {
    back.drc_region[i].ratio = roundf(back.drc_region[i].ratio * 1e4f) / 1e4f;
  }
  memcpy(b, base, size);
  tas57xx_cram_sink_t sb = {.image = b, .image_size = size};
  esp_err_t e2 = tas57xx_hf3_apply(&sb, &back);
  int trip = differing(a, b, size);
  int32_t wa, wb;
  printf("D");
  for (int w = 0; w < 256; w++) {
    if (tas57xx_cram_read_image(a, size, w, &wa, 1) == ESP_OK &&
        tas57xx_cram_read_image(b, size, w, &wb, 1) == ESP_OK && wa != wb) {
      printf(" %d:%d", w, wb - wa);
    }
  }
  printf("\n");
  s_log = 1;
  printf("R %d %d %d idem %d trip %d hpf %.3f %.3f eff %d %d harm %d %d "
         "pbe %d %d sense %.3f %.3f %.3f %.3f dbe %.3f %.3f %.3f %.3f\n",
         e1, e2, e3, idem, trip, cfg.pbe.hpf_hz, back.pbe.hpf_hz,
         cfg.pbe.effect, back.pbe.effect, cfg.pbe.harmonic, back.pbe.harmonic,
         cfg.pbe_enabled, back.pbe_enabled, cfg.sense_lower_hz,
         cfg.sense_upper_hz, back.sense_lower_hz, back.sense_upper_hz,
         cfg.dbe_lower_db, cfg.dbe_upper_db, back.dbe_lower_db,
         back.dbe_upper_db);
  free(a);
  free(b);
  free(c);
}

int main(int argc, char **argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: hf_flows data/hf cases seed\n");
    return 2;
  }
  int cases = atoi(argv[2]);
  s_seed = strtoull(argv[3], NULL, 10);
  static const uint32_t rates[] = {44100, 48000};
  for (int flow = 1; flow <= 3; flow += 2) {
    for (int r = 0; r < 2; r++) {
      char path[512];
      snprintf(path, sizeof(path), "%s/base-hf%d-%u.bin", argv[1], flow,
               rates[r]);
      size_t size;
      uint8_t *base = load(path, &size);
      for (int n = 0; n <= cases; n++) {
        if (flow == 1) {
          hf1_case(base, size, rates[r], n);
        } else {
          hf3_case(base, size, rates[r], n);
        }
      }
      free(base);
    }
  }
  return 0;
}
