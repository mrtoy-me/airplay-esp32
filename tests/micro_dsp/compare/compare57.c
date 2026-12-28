/* Old (upstream 8bf3084) against new (micro-dsp) TAS57xx biquad packing.
 * The old file is compiled with its symbols prefixed old_ by run.py. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tas57xx_cram.h"

float old_tas57xx_bq_pack(const tas57xx_bq_t *, uint32_t, tas57xx_bq_layout_t,
                          int32_t[TAS57XX_BQ_WORDS]);

esp_err_t board_i2c_write(i2c_master_dev_handle_t dev, uint8_t reg,
                          const uint8_t *data, size_t len) {
  (void)dev, (void)reg, (void)data, (void)len;
  return ESP_OK;
}

static const char *const TYPES[] = {
    "bypass",   "peak Q",    "peak oct", "low shelf", "high shelf",
    "low pass", "high pass", "band pass", "notch",    "phase 1",
    "phase 2",  "custom"};
static const char *const SUBS[] = {"VarQ", "BW1", "BW2", "Bessel", "Cheb",
                                   "LR2"};

/* {b0, b1, b2, a1, a2}, standard signs, from the words of either layout */
static void plain(const int32_t w[5], tas57xx_bq_layout_t layout, double c[5]) {
  const double u = 8388607.0;
  if (layout == TAS57XX_BQ_DEN_FIRST) {
    c[0] = 2 * w[2] / u, c[1] = 4 * w[3] / u, c[2] = 2 * w[4] / u;
    c[3] = -2 * w[0] / u, c[4] = -w[1] / u;
  } else {
    c[0] = w[0] / u, c[1] = 2 * w[1] / u, c[2] = w[2] / u;
    c[3] = -2 * w[3] / u, c[4] = -w[4] / u;
  }
}

static double mag_db(const double c[5], double f, double fs) {
  const double w = 2.0 * M_PI * f / fs;
  const double cr = cos(w), ci = -sin(w), c2r = cos(2 * w), c2i = -sin(2 * w);
  const double nr = c[0] + c[1] * cr + c[2] * c2r, ni = c[1] * ci + c[2] * c2i;
  const double dr = 1.0 + c[3] * cr + c[4] * c2r, di = c[3] * ci + c[4] * c2i;
  return 10.0 * log10((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-300);
}

typedef struct {
  int n, differ, far, atten_differ, refused, over01, over1;
  long lsb;
  double resp;
  tas57xx_bq_t worst;
  double worst_fs;
} stats_t;
/* all settings, and typical ones: up to 16 kHz, Q 0.5 to 5, up to 2 octaves,
 * a notch no wider than half its frequency */
static stats_t S[2][TAS57XX_BQ_TYPE_MAX][TAS57XX_BQ_SUB_MAX];

int main(void) {
  const double rates[] = {44100, 48000, 96000};
  static const float qs[] = {0.1f, 0.3f, 0.5f, 0.707f, 1.0f, 2.0f, 5.0f, 20.0f};
  static const float gs[] = {-15, -6, -3.5f, -1, 0.5f, 2.9f, 3.1f, 6, 12};
  for (int r = 0; r < 3; r++) {
    const double fs = rates[r];
    for (int t = 1; t < TAS57XX_BQ_CUSTOM; t++) {
      for (int sub = 0; sub < TAS57XX_BQ_SUB_MAX; sub++) {
        const bool pass = t == TAS57XX_BQ_LOWPASS || t == TAS57XX_BQ_HIGHPASS;
        if (sub && !pass) break;
        for (int fi = 0; fi <= 24; fi++) {
          for (int qi = 0; qi < 8; qi++) {
            for (int gi = 0; gi < 9; gi++) {
              for (int layout = 0; layout < 2; layout++) {
                const bool octaves =
                    t == TAS57XX_BQ_PEAKING_BW || t == TAS57XX_BQ_PHASE_2;
                const bool typical = fi <= 23 && (octaves ? qi <= 5 : qi >= 2 && qi <= 6);
                for (int pass_ = 0; pass_ < 2; pass_++) {
                if (pass_ == 1 && !typical) break;
                stats_t *s = &S[pass_][t][sub];
                tas57xx_bq_t bq = {0};
                bq.type = t;
                bq.subtype = sub;
                bq.freq_hz = 20.0f * powf(1000.0f, fi / 24.0f);
                bq.q = t == TAS57XX_BQ_NOTCH ? bq.freq_hz / (4.0f * qs[qi])
                                             : qs[qi];
                bq.gain_db = gs[gi];
                int32_t a[5], b[5];
                const float aa = old_tas57xx_bq_pack(&bq, fs, layout, a);
                const float ab = tas57xx_bq_pack(&bq, fs, layout, b);
                s->n++;
                long d = 0;
                for (int i = 0; i < 5; i++) d = labs((long)a[i] - b[i]) > d ? labs((long)a[i] - b[i]) : d;
                if (d > 2 && getenv("SHOW"))
                  printf("%s fs %.0f f %.1f q %g g %+g L%d: old [%d %d %d %d %d] %.2f dB,"
                         " new [%d %d %d %d %d] %.2f dB\n", TYPES[t], fs, bq.freq_hz, bq.q,
                         bq.gain_db, layout, a[0], a[1], a[2], a[3], a[4], aa, b[0], b[1],
                         b[2], b[3], b[4], ab);
                {
                  int32_t u[5];
                  tas57xx_bq_unity(layout, u);
                  bool nu = true, ou = true;
                  for (int i = 0; i < 5; i++) {
                    nu = nu && b[i] == u[i];
                    ou = ou && a[i] == u[i];
                  }
                  if (nu && !ou) s->refused++;
                }
                if (d) s->differ++;
                if (d > 2) s->far++;
                if (d > s->lsb) s->lsb = d;
                if (fabsf(aa - ab) > 1e-4f) s->atten_differ++;
                double ca[5], cb[5];
                plain(a, layout, ca);
                plain(b, layout, cb);
                const double ga = pow(10, aa / 20), gb = pow(10, ab / 20);
                double dr = 0;
                for (int k = 0; k < 300; k++) {
                  const double f = 10.0 * pow(fmin(20000, 0.45 * fs) / 10.0, k / 299.0);
                  const double ma = mag_db(ca, f, fs) - 20 * log10(ga);
                  const double mb = mag_db(cb, f, fs) - 20 * log10(gb);
                  if (ma > -40 || mb > -40) dr = fmax(dr, fabs(ma - mb));
                }
                if (pass_ == 0 && getenv("MID") && fs == 48000 && fi == 12 && layout == 0 &&
                    (gi == 1 || gi == 7) && (t == 2 || t == 7 || t == 8 || t == 10))
                  printf("%-9s %6.0f Hz q %-6g %+5g dB: worst %.2f dB apart, at f0 old %+.2f new %+.2f\n",
                         TYPES[t], bq.freq_hz, bq.q, bq.gain_db, dr,
                         mag_db(ca, bq.freq_hz, fs) - 20 * log10(ga),
                         mag_db(cb, bq.freq_hz, fs) - 20 * log10(gb));
                if (dr > 0.1) s->over01++;
                if (dr > 1.0) s->over1++;
                if (dr > s->resp) s->resp = dr, s->worst = bq, s->worst_fs = fs;
                }
              }
            }
          }
        }
      }
    }
  }
  for (int g = 0; g < 2; g++) {
    printf("%s\n", g ? "\ntypical settings" : "all settings");
  printf("%-11s %-6s %6s %7s %6s %6s %7s %7s %8s  %s\n", "type", "align",
         "cases", "words", "atten", "unity", ">0.1dB", ">1dB", "worst dB",
         "worst case");
  for (int t = 1; t < TAS57XX_BQ_CUSTOM; t++)
    for (int sub = 0; sub < TAS57XX_BQ_SUB_MAX; sub++) {
      stats_t *s = &S[g][t][sub];
      if (!s->n) continue;
      printf("%-11s %-6s %6d %7d %6d %6d %7d %7d %8.2f  %.0f Hz q%.3g %+g dB "
             "@%.0f\n",
             TYPES[t],
             t == TAS57XX_BQ_LOWPASS || t == TAS57XX_BQ_HIGHPASS ? SUBS[sub] : "",
             s->n, s->differ, s->atten_differ, s->refused, s->over01, s->over1,
             s->resp, s->worst.freq_hz, s->worst.q, s->worst.gain_db,
             s->worst_fs);
    }
  }
  return 0;
}
