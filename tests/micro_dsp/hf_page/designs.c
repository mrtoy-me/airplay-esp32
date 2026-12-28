/* Prints the TAS57xx driver's designs over a grid, one JSON object a line,
 * for page.js to check the web page's copy of them. */
#include "tas57xx_cram.c"

#include <stdio.h>

esp_err_t board_i2c_write(i2c_master_dev_handle_t dev, uint8_t reg,
                          const uint8_t *data, size_t len) {
  (void)dev, (void)reg, (void)data, (void)len;
  return ESP_OK;
}

int main(void) {
  static const float qs[] = {0.1f, 0.3f, 0.5f, 0.707f, 1.0f, 2.0f, 5.0f, 20.0f};
  static const float gs[] = {-15, -6, -1, 3.1f, 6, 12};
  static const double rates[] = {44100, 48000, 96000};
  for (int r = 0; r < 3; r++)
    for (int t = 1; t < TAS57XX_BQ_CUSTOM; t++)
      for (int sub = 0; sub < TAS57XX_BQ_SUB_MAX; sub++) {
        if (sub && t != TAS57XX_BQ_LOWPASS && t != TAS57XX_BQ_HIGHPASS) break;
        for (int fi = 0; fi <= 12; fi++)
          for (int qi = 0; qi < 8; qi++)
            for (int gi = 0; gi < 6; gi++) {
              tas57xx_bq_t bq = {0};
              bq.type = t;
              bq.subtype = sub;
              bq.freq_hz = 20.0f * powf(1000.0f, fi / 12.0f);
              bq.q = t == TAS57XX_BQ_NOTCH ? bq.freq_hz / (4.0f * qs[qi]) : qs[qi];
              bq.gain_db = gs[gi];
              const micro_dsp_biquad c = design(&bq, rates[r]);
              printf("{\"type\":%d,\"sub\":%d,\"freq\":%.9g,\"q\":%.9g,\"gain\":%.9g,"
                     "\"fs\":%.0f,\"c\":[%.17g,%.17g,%.17g,%.17g,%.17g]}\n",
                     t, sub, bq.freq_hz, bq.q, bq.gain_db, rates[r], c.b0, c.b1,
                     c.b2, c.a1, c.a2);
            }
      }
  return 0;
}
