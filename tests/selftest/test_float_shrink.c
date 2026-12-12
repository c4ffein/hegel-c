/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Float draws with options shrink like the plain ones, inside what the
** options leave: toward the simplest value still allowed, a finite value
** before an infinity, an infinity before NaN.
**
** EXPECTED_SHRINK: 1 0.875 nan inf 9.9871840825684222e+307 771 1 1
**
** In order:
**   (0, 100]     an excluded minimum: every share below 2.5 fails, and the
**                shrunk one is 1, the simplest double left, not the first
**                one above 0
**   [0, 1)       an excluded maximum: fails from 0.875 up, shrinks to 0.875
**   allow_nan    a failure only NaN shows shrinks to NaN
**   allow_nan    a failure the infinities show too shrinks to +inf
**   finite only  (allow_infinity off, no bounds) an overflow of finite
**                values: the smallest double that overflows, the one
**                right above DBL_MAX / 1.8
**   float        finite only: the first whole number of decibels whose
**                gain overflows a float
**   [0, 1]       the [0, 1) property with its maximum back in: 1, drawn
**                with the plain draw, then with zero options
** Same result on 20 seeds and 20 unseeded runs (libhegel 0.53.5).
**
** Three layers:
**   1. Functions under test — bar_columns () rounds a small share down to
**      no bar, bucket_of () rounds to nearest, clamp () lets NaN through,
**      squash () divides inf by inf, fahrenheit () overflows, gain ()
**      overflows a float
**   2. Hegel tests          — one property per function; the failing value
**      is kept
**   3. Makefile runner      — TESTS_SHRINK; all eight runs fail, nofork
**      (the last failing value is the shrunk one), main prints them on one
**      "shrunk:" line and exits 1 */

#include "hegel_c.h"

#include <math.h>
#include <stdio.h>

/* ---- Layer 1: functions under test ---- */

/* Columns of a 40-column bar for a share in percent. */
static int bar_columns (double percent)
{
  return (int) (percent * 40 / 100);   /* BUG: a small positive share gets no bar */
}

/* The bucket (0 .. n - 1) of u in [0, 1). */
static int bucket_of (double u, int n)
{
  return (int) lround (u * n);         /* BUG: rounds to nearest; n for the top of the range */
}

static double clamp (double x, double lo, double hi)
{
  return x < lo ? lo : x > hi ? hi : x;   /* BUG: NaN fails both tests */
}

/* Any double squashed into [-1, 1]. */
static double squash (double x)
{
  return x / (1 + fabs (x));           /* BUG: inf / inf */
}

static double fahrenheit (double celsius)
{
  return celsius * 1.8 + 32;           /* BUG: overflows for finite input */
}

/* The amplitude ratio of a gain in decibels. */
static float gain (float decibels)
{
  return powf (10, decibels / 20);     /* BUG: past FLT_MAX from 770.6 dB */
}

/* ---- Layer 2: properties ---- */

static double shrunk[8];
static int    slot;                     /* where the running property keeps its value */

static void prop_bar (hegel_testcase * tc)
{
  double share = hegel_draw_double_with (tc, 0.0, 100.0,
                                         &(hegel_float_options){ .exclude_min = true });
  if (bar_columns (share) < 1) shrunk[slot] = share;
  HEGEL_ASSERT (bar_columns (share) >= 1, "a share of %g%% has no bar", share);
}

/* The same property through the three ways of drawing: an excluded
** maximum, then the maximum included: the plain draw, zero options. */
static void prop_bucket (hegel_testcase * tc)
{
  static const hegel_float_options open_top = { .exclude_max = true }, none = { 0 };
  double u = slot == 1 ? hegel_draw_double_with (tc, 0.0, 1.0, &open_top)
           : slot == 6 ? hegel_draw_double (tc, 0.0, 1.0)
                       : hegel_draw_double_with (tc, 0.0, 1.0, &none);
  if (bucket_of (u, 4) > 3) shrunk[slot] = u;
  HEGEL_ASSERT (bucket_of (u, 4) <= 3, "%g is in bucket %d of 4", u, bucket_of (u, 4));
}

static void prop_clamp (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, -INFINITY, INFINITY,
                                     &(hegel_float_options){ .allow_nan = true });
  double y = clamp (x, 0, 1);
  if (!(y >= 0 && y <= 1)) shrunk[slot] = x;
  HEGEL_ASSERT (y >= 0 && y <= 1, "clamp (%g) = %g", x, y);
}

static void prop_squash (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, -INFINITY, INFINITY,
                                     &(hegel_float_options){ .allow_nan = true });
  double y = squash (x);
  if (!(y >= -1 && y <= 1)) shrunk[slot] = x;
  HEGEL_ASSERT (y >= -1 && y <= 1, "squash (%g) = %g", x, y);
}

static const hegel_float_options finite_only = { .allow_infinity = HEGEL_OFF };

static void prop_fahrenheit (hegel_testcase * tc)
{
  double c = hegel_draw_double_with (tc, -INFINITY, INFINITY, &finite_only);
  if (!isfinite (fahrenheit (c))) shrunk[slot] = c;
  HEGEL_ASSERT (isfinite (fahrenheit (c)), "%g C is %g F", c, fahrenheit (c));
}

static void prop_gain (hegel_testcase * tc)
{
  float db = hegel_draw_float_with (tc, -INFINITY, INFINITY, &finite_only);
  if (!isfinite (gain (db))) shrunk[slot] = db;
  HEGEL_ASSERT (isfinite (gain (db)), "a gain of %g dB is %g", (double) db, (double) gain (db));
}

/* ---- Layer 3: runner (see Makefile TESTS_SHRINK) ---- */

int main (void)
{
  static void (* const props[8]) (hegel_testcase *) = {
    prop_bar, prop_bucket, prop_clamp, prop_squash, prop_fahrenheit, prop_gain,
    prop_bucket, prop_bucket
  };
  hegel_run_options o = { .test_cases = 2000 };
  int failed = 0;
  for (slot = 0; slot < 8; slot++) failed += hegel_run_test_nofork_with (props[slot], &o);
  printf ("shrunk:");
  for (int i = 0; i < 8; i++) {
    if (isnan (shrunk[i])) printf (" nan");     /* whatever its sign bit */
    else printf (" %.17g", shrunk[i]);
  }
  printf ("\n");
  return failed == 8 ? 1 : 0;
}
