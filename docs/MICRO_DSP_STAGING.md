# What is different in `micro-dsp-staging`

This page lists what is different in the branch `micro-dsp-staging`. [MICRO_DSP_FORK.md](MICRO_DSP_FORK.md) describes
the whole fork.

## Where it comes from

The branch is the [`staging`](https://github.com/rbouteiller/airplay-esp32/tree/staging) branch of the original
project, rbouteiller/airplay-esp32, taken on 2026-12-28 at commit 8bf3084, with micro-dsp added. `staging` holds work
that is not in the project's `main` yet.

## `micro-dsp-staging` compared with the original `staging`

For the same settings, these TAS57xx filters differ between the original project's `staging` and this fork's
`micro-dsp-staging`. In the last column, "exact" means the same coefficients, byte for byte.

| Filter | Original `staging` | `micro-dsp-staging` | Difference between the two | Likely heard | `micro-dsp-staging` match to the manufacturer's tuning software |
| --- | --- | --- | --- | --- | --- |
| Low shelf, boost, Q 0.707 | moves the frequency for boosts above 3 dB | moves the frequency from 6 dB | up to 2 dB at +3.1 dB, 0.8 dB at +4.5 dB; from +6 dB, at most 0.03 dB for a shelf up to 1 kHz, and more above that (0.4 dB for a +12 dB shelf at 5 kHz) | possibly, just above 3 dB | exact, checked from +3.1 to +12 dB |
| Low shelf, cut, Q 0.707 | never moves the frequency | moves the frequency from 6 dB | none below 6 dB; 1.5 dB at -9 dB, 3 dB at -12 dB | yes, for large cuts | exact at -6 dB; larger cuts not checked |
| High shelf, boost or cut, Q 0.707 | never moves the frequency | moves the frequency from 6 dB | none below 6 dB; 1.5 dB at 9 dB, 3 dB at 12 dB | yes, for large gains | exact at +6 dB; larger gains not checked |
| EQ by bandwidth | RBJ peak filter | Zolzer peak filter | none at the centre; about 1 dB on the skirts at +-6 dB | possibly, for wide bands | exact |
| Band pass | RBJ band pass, centred on the frequency by ratio | Mitra band pass, centred halfway between its edges in Hz | 0.06 dB at Q 20, 0.75 dB at Q 2, 2.5 dB at Q 1, 6 dB at Q 0.707 | yes at Q 1 and below, possibly at Q 2 | exact |
| Notch | RBJ notch | Mitra notch of the same width | only near the dip | no | exact |
| 2nd order phase shift | RBJ all pass | Mitra all pass | phase only; the level is flat in both | not on its own | exact |

When a shelf moves the frequency, the frequency entered is the point 3 dB short of the full gain. Otherwise it is the
point of half the gain.

Every other TAS57xx filter is the same in both: the equalizer by Q, Butterworth, Bessel, Chebyshev,
Linkwitz-Riley, variable Q, the 1st order phase shift, and shelves at any other Q.

The TAS58xx filters differ only in rounding, as [MICRO_DSP_FORK.md](MICRO_DSP_FORK.md#tas58xx) describes.

## `micro-dsp-staging` compared with the fork's `micro-dsp`

`micro-dsp` is the fork's version of the project's `main`. This branch adds:

- Everything new in `staging`, such as HybridFlow 4 for the TAS57xx and one firmware image for each chip, with the
  board chosen on the web page.
- micro-dsp for the filters of HybridFlow 4. HybridFlow 4 uses the same design code as HybridFlow 1 and 3.
- The shelves of the manufacturer's tuning software at a Q of 0.707, from micro-dsp. In `micro-dsp` the shelves are
  those of `main`, whose frequency does not move.
- `tests/tas57xx_bq` from `staging`, which checks the filters against captures from the manufacturer's tuning software.

The Chebyshev filters are the same in both branches. They are not in the table above because `staging` has corrected
their level, so the original project now gives the same result.

## How it was checked

- The host tests pass, including the 14 captures in `tests/tas57xx_bq`, which the filters match exactly.
- The TAS57xx web page draws the filters the driver designs, within 7.2e-6 dB.
- This branch has not been run on a board. The `micro-dsp` branch has, on a Louder Rover (TAS5805M).
