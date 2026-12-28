/* Old (upstream 8bf3084) against new (micro-dsp) TAS58xx filter designer.
 * The old file is compiled with its symbols prefixed old_ by run.py. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tas58xx_biquad.h"

void old_tas58xx_bq_design(const tas58xx_bq_t *, double, double[5]);
void old_tas58xx_bq_pack(const double[5], uint8_t[TAS58XX_BQ_COEFF_BYTES]);
bool old_tas58xx_bq_fits(const tas58xx_bq_t *);
float old_tas58xx_bq_chain_peak_db(const double (*)[5], int, double, float *);
void old_tas58xx_bq_unpack(const uint8_t[TAS58XX_BQ_COEFF_BYTES], tas58xx_bq_t *);
void old_tas58xx_bq_design_packed(const tas58xx_bq_t *, double,
                                  uint8_t[TAS58XX_BQ_COEFF_BYTES]);

static const char *const TYPES[] = {
    "bypass", "peak Q", "peak BW", "bass shelf", "treble shelf", "low pass",
    "high pass", "band pass", "notch", "phase shift", "custom"};
static const char *const SUBS[] = {"BW1", "BW2", "Bessel", "LR2", "VarQ",
                                   "Cheb"};

static double mag_db(const double c[5], double f, double fs) {
  const double w = 2.0 * M_PI * f / fs;
  const double cr = cos(w), ci = -sin(w), c2r = cos(2 * w), c2i = -sin(2 * w);
  const double nr = c[0] + c[1] * cr + c[2] * c2r, ni = c[1] * ci + c[2] * c2i;
  const double dr = 1.0 - c[3] * cr - c[4] * c2r, di = -c[3] * ci - c[4] * c2i;
  return 10.0 * log10((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-300);
}

typedef struct {
  int n;
  double coeff, resp, resp_audible;
  tas58xx_bq_t worst;
  double worst_fs;
  int fits_differ, fits_old_only, fits_new_only;
  tas58xx_bq_t fits_example;
  long words, words_differ, words_worse;
} stats_t;

static stats_t S[TAS58XX_BQ_TYPE_COUNT][TAS58XX_BQ_SUB_COUNT];

static void one(const tas58xx_bq_t *bq, double fs) {
  stats_t *s = &S[bq->type][bq->type == TAS58XX_BQ_LOWPASS ||
                                     bq->type == TAS58XX_BQ_HIGHPASS
                                 ? bq->sub
                                 : 0];
  double a[5], b[5];
  old_tas58xx_bq_design(bq, fs, a);
  tas58xx_bq_design(bq, fs, b);
  s->n++;
  double dc = 0;
  for (int i = 0; i < 5; i++) dc = fmax(dc, fabs(a[i] - b[i]));
  double dr = 0, da = 0;
  for (int k = 0; k < 400; k++) {
    const double f = 10.0 * pow(fmin(20000, 0.45 * fs) / 10.0, k / 399.0);
    const double ma = mag_db(a, f, fs), mb = mag_db(b, f, fs);
    double d = fabs(ma - mb);
    if (ma < -100 && mb < -100) d = 0;
    dr = fmax(dr, d);
    if (ma > -40 || mb > -40) da = fmax(da, d);
  }
  if (dc > 1e-6 && getenv("SHOW") && s->coeff <= 1e-6) {
    printf("%s %.1f Hz bw %.1f fs %.0f inv %d\n old %.9f %.9f %.9f %.9f %.9f\n"
           " new %.9f %.9f %.9f %.9f %.9f\n",
           TYPES[bq->type], bq->freq_hz, bq->bandwidth_hz, fs, bq->invert, a[0],
           a[1], a[2], a[3], a[4], b[0], b[1], b[2], b[3], b[4]);
  }
  s->coeff = fmax(s->coeff, dc);
  s->resp = fmax(s->resp, dr);
  if (da > s->resp_audible) {
    s->resp_audible = da;
    s->worst = *bq;
    s->worst_fs = fs;
  }
  /* packing of the same coefficients: words that change, and by how much */
  uint8_t pa[20], pb[20];
  old_tas58xx_bq_pack(b, pa);
  tas58xx_bq_pack(b, pb);
  for (int i = 0; i < 5; i++) {
    int32_t wa = (int32_t)((uint32_t)pa[4 * i] << 24 | pa[4 * i + 1] << 16 |
                           pa[4 * i + 2] << 8 | pa[4 * i + 3]);
    int32_t wb = (int32_t)((uint32_t)pb[4 * i] << 24 | pb[4 * i + 1] << 16 |
                           pb[4 * i + 2] << 8 | pb[4 * i + 3]);
    s->words++;
    if (wa != wb) s->words_differ++;
    if (llabs((long long)wa - wb) > 1) {
      if (getenv("SHOW") && s->words_worse == 0)
        printf("word %d of %s: %.9f packs to %ld (old) and %ld (new)\n", i,
               TYPES[bq->type], b[i], (long)wa, (long)wb);
      s->words_worse++;
    }
  }
}

static void fits(const tas58xx_bq_t *bq) {
  stats_t *s = &S[bq->type][bq->type == TAS58XX_BQ_LOWPASS ||
                                     bq->type == TAS58XX_BQ_HIGHPASS
                                 ? bq->sub
                                 : 0];
  const bool o = old_tas58xx_bq_fits(bq), n = tas58xx_bq_fits(bq);
  if (o != n) {
    if (!s->fits_differ) s->fits_example = *bq;
    s->fits_differ++;
    if (o) s->fits_old_only++;
    else s->fits_new_only++;
  }
}

static void chains(void) {
  srand(1);
  const double rates[] = {44100, 48000, 88200, 96000};
  double worst_db = 0, worst_hz = 0;
  int n = 0, far = 0;
  for (int t = 0; t < 4000; t++) {
    const double fs = rates[t % 4];
    const int count = 1 + rand() % 8;
    double c[8][5];
    for (int i = 0; i < count; i++) {
      tas58xx_bq_t bq;
      tas58xx_bq_init_bypass(&bq);
      bq.type = 1 + rand() % 9;
      bq.sub = rand() % TAS58XX_BQ_SUB_COUNT;
      bq.freq_hz = 20.0f * powf(1000.0f, rand() / (float)RAND_MAX);
      bq.q = 0.3f + 8.0f * rand() / (float)RAND_MAX;
      bq.bandwidth_hz = bq.freq_hz / bq.q;
      bq.gain_db = -15.0f + 30.0f * rand() / (float)RAND_MAX;
      bq.ripple_db = 0.5f + 2.5f * rand() / (float)RAND_MAX;
      tas58xx_bq_design_chip(&bq, fs, c[i]);
    }
    float ha = 0, hb = 0;
    const float a = old_tas58xx_bq_chain_peak_db(c, count, fs, &ha);
    const float b = tas58xx_bq_chain_peak_db(c, count, fs, &hb);
    n++;
    if (fabsf(a - b) > worst_db) worst_db = fabsf(a - b), worst_hz = hb;
    if (fabsf(a - b) > 0.01f) {
      far++;
      if (getenv("SHOW") && far <= 6)
        printf("chain %d fs %.0f: old %.4f dB at %.2f Hz, new %.4f dB at %.2f "
               "Hz\n", count, fs, a, ha, b, hb);
    }
  }
  printf("chain peak: %d random chains of 1-8 sections, worst %.4f dB apart "
         "(at %.1f Hz), %d more than 0.01 dB apart\n",
         n, worst_db, worst_hz, far);
}

/* Custom coefficients, as entered on the EQ page or read back from a flow:
 * random poles inside, on and outside the unit circle, random zeros. */
static void customs(void) {
  enum { N = 200000 };
  int fits_differ[2][2] = {{0, 0}, {0, 0}}; /* [stable][new fits] */
  int stable_count = 0;
  long words = 0, differ = 0, worst = 0, big = 0;
  unsigned long long seed = 7;
  for (int n = 0; n < N; n++) {
    double u[6];
    for (int i = 0; i < 6; i++) {
      seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
      u[i] = (double)(seed >> 11) / 9007199254740992.0;
    }
    const double r = 0.5 + 0.55 * u[0], theta = M_PI * u[1];
    const double a1 = -2.0 * r * cos(theta), a2 = r * r;
    tas58xx_bq_t bq;
    tas58xx_bq_init_bypass(&bq);
    bq.type = TAS58XX_BQ_CUSTOM;
    bq.coeff[0] = (float)(8.0 * u[2] - 4.0);
    bq.coeff[1] = (float)(8.0 * u[3] - 4.0);
    bq.coeff[2] = (float)(8.0 * u[4] - 4.0);
    bq.coeff[3] = (float)-a1;
    bq.coeff[4] = (float)-a2;
    const bool stable = r < 1.0;
    stable_count += stable;
    const bool o = old_tas58xx_bq_fits(&bq), f = tas58xx_bq_fits(&bq);
    if (o != f) {
      fits_differ[stable][f]++;
    }
    if (o && f) {
      uint8_t ob[TAS58XX_BQ_COEFF_BYTES], nb[TAS58XX_BQ_COEFF_BYTES];
      double oc[5], nc[5];
      old_tas58xx_bq_design(&bq, 48000, oc);
      tas58xx_bq_design(&bq, 48000, nc);
      old_tas58xx_bq_pack(oc, ob);
      tas58xx_bq_pack(nc, nb);
      for (int i = 0; i < 5; i++) {
        const int32_t x = (int32_t)((uint32_t)ob[i * 4] << 24 |
                                    (uint32_t)ob[i * 4 + 1] << 16 |
                                    (uint32_t)ob[i * 4 + 2] << 8 | ob[i * 4 + 3]);
        const int32_t y = (int32_t)((uint32_t)nb[i * 4] << 24 |
                                    (uint32_t)nb[i * 4 + 1] << 16 |
                                    (uint32_t)nb[i * 4 + 2] << 8 | nb[i * 4 + 3]);
        const long d = labs((long)x - (long)y);
        words++;
        differ += d != 0;
        if (d > 2) {
          big++;
        }
        if (d > worst) {
          worst = d;
          printf("worst so far: word %d, %ld LSB; b %.6f %.6f %.6f a1 %.6f a2 "
                 "%.6f (r %.4f, %.1f Hz)\n",
                 i, d, bq.coeff[0], bq.coeff[1], bq.coeff[2], a1, a2, r,
                 theta * 48000 / (2 * M_PI));
        }
      }
    }
  }
  printf("custom coefficients: %d sets (%d with stable poles); fits decided "
         "differently: stable %d (old only) %d (new only), unstable %d (old "
         "only) %d (new only); packed where both fit: %ld of %ld words "
         "differ, %ld by more than 2 LSB, by at most %ld LSB\n",
         N, stable_count, fits_differ[1][0], fits_differ[1][1],
         fits_differ[0][0], fits_differ[0][1], differ, words, big, worst);
}

static int32_t word_at(const uint8_t *b, int i) {
  return (int32_t)((uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 |
                   (uint32_t)b[i * 4 + 2] << 8 | b[i * 4 + 3]);
}

/* A flow's chain read back as custom coefficients and written again, each
 * version with its own pack and unpack: how far the words move. */
static void read_back(void) {
  const double rates[] = {44100, 48000, 88200, 96000};
  long words = 0, moved[2] = {0, 0}, worst[2] = {0, 0}, big[2] = {0, 0};
  srand(11);
  for (int n = 0; n < 50000; n++) {
    tas58xx_bq_t bq;
    tas58xx_bq_init_bypass(&bq);
    bq.type = 1 + rand() % (TAS58XX_BQ_CUSTOM - 1);
    bq.sub = rand() % TAS58XX_BQ_SUB_COUNT;
    bq.freq_hz = 10.0f * powf(2000.0f, rand() / (float)RAND_MAX);
    bq.q = 0.3f + 8.0f * rand() / (float)RAND_MAX;
    bq.bandwidth_hz = bq.freq_hz / bq.q;
    bq.gain_db = -15.0f + 30.0f * rand() / (float)RAND_MAX;
    const double fs = rates[n % 4];
    for (int v = 0; v < 2; v++) {
      uint8_t w1[TAS58XX_BQ_COEFF_BYTES], w2[TAS58XX_BQ_COEFF_BYTES];
      tas58xx_bq_t back;
      if (v == 0) {
        old_tas58xx_bq_design_packed(&bq, fs, w1);
        old_tas58xx_bq_unpack(w1, &back);
        old_tas58xx_bq_design_packed(&back, fs, w2);
      } else {
        tas58xx_bq_design_packed(&bq, fs, w1);
        tas58xx_bq_unpack(w1, &back);
        tas58xx_bq_design_packed(&back, fs, w2);
      }
      for (int i = 0; i < 5; i++) {
        const long d = labs((long)word_at(w1, i) - (long)word_at(w2, i));
        words += v == 0;
        moved[v] += d != 0;
        big[v] += d > 2;
        if (d > worst[v]) worst[v] = d;
      }
    }
  }
  printf("read back and written again, 50000 designs: words that move: "
         "upstream %ld of %ld (%ld by more than 2 LSB, at most %ld), fork %ld "
         "(%ld by more than 2 LSB, at most %ld)\n",
         moved[0], words, big[0], worst[0], moved[1], big[1], worst[1]);
}

int main(void) {
  const double rates[] = {32000, 44100, 48000, 88200, 96000};
  for (int r = 0; r < 5; r++) {
    const double fs = rates[r];
    for (int t = 1; t < TAS58XX_BQ_CUSTOM; t++) {
      for (int sub = 0; sub < TAS58XX_BQ_SUB_COUNT; sub++) {
        if (sub && t != TAS58XX_BQ_LOWPASS && t != TAS58XX_BQ_HIGHPASS)
          break;
        for (int fi = 0; fi <= 30; fi++) {
          for (int qi = 0; qi < 6; qi++) {
            for (int gi = 0; gi < 7; gi++) {
              tas58xx_bq_t bq;
              tas58xx_bq_init_bypass(&bq);
              bq.type = t;
              bq.sub = sub;
              bq.freq_hz = 10.0f * powf(2000.0f, fi / 30.0f);
              static const float qs[] = {0.3f, 0.5f, 0.707f, 1.4f, 4.0f, 12.0f};
              static const float gs[] = {-15, -6, -1, 0.5f, 3, 9, 15};
              static const float rs[] = {0.1f, 0.5f, 1, 2, 3, 6};
              bq.q = qs[qi];
              bq.bandwidth_hz = bq.freq_hz / qs[qi];
              bq.gain_db = gs[gi];
              bq.ripple_db = rs[qi];
              bq.invert = gi == 1;
              one(&bq, fs);
              if (r == 0) fits(&bq);
            }
          }
        }
      }
    }
  }
  printf("%-13s %-6s %6s %10s %10s %10s  %s\n", "type", "align", "designs",
         "coeff", "resp dB", ">-40dB", "worst");
  for (int t = 1; t < TAS58XX_BQ_CUSTOM; t++) {
    for (int sub = 0; sub < TAS58XX_BQ_SUB_COUNT; sub++) {
      stats_t *s = &S[t][sub];
      if (!s->n) continue;
      printf("%-13s %-6s %6d %10.2e %10.2e %10.2e  %.0f Hz Q%.3g bw%.0f "
             "%+g dB r%.2g @%.0f\n",
             TYPES[t],
             (t == TAS58XX_BQ_LOWPASS || t == TAS58XX_BQ_HIGHPASS) ? SUBS[sub]
                                                                   : "",
             s->n, s->coeff, s->resp, s->resp_audible, s->worst.freq_hz,
             s->worst.q, s->worst.bandwidth_hz, s->worst.gain_db,
             s->worst.ripple_db, s->worst_fs);
    }
  }
  long words = 0, differ = 0, worse = 0;
  int fd = 0;
  for (int t = 0; t < TAS58XX_BQ_TYPE_COUNT; t++) {
    for (int sub = 0; sub < TAS58XX_BQ_SUB_COUNT; sub++) {
      stats_t *s = &S[t][sub];
      words += s->words, differ += s->words_differ, worse += s->words_worse;
      if (s->fits_differ) {
        fd += s->fits_differ;
        printf("fits differ: %s %s %d (old only %d, new only %d), e.g. %.0f Hz "
               "Q%.3g bw%.0f %+g dB\n",
               TYPES[t], SUBS[sub], s->fits_differ, s->fits_old_only,
               s->fits_new_only, s->fits_example.freq_hz, s->fits_example.q,
               s->fits_example.bandwidth_hz, s->fits_example.gain_db);
      }
    }
  }
  printf("fits: %d designs decided differently\n", fd);
  printf("packing the same coefficients: %ld of %ld words differ (%.1f%%), %ld "
         "by more than 1 LSB\n",
         differ, words, 100.0 * differ / words, worse);
  chains();
  customs();
  read_back();
  return 0;
}
