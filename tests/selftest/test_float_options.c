/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Float draws with options (hegel_draw_float_with / hegel_draw_double_with):
** an excluded bound is never drawn while the value next to it is; NaN and
** the infinities turn up when allowed and never otherwise; and zero options
** (or NULL) are the plain draws, value for value.  Run PASSES (exit 0).
**
** Three layers:
**   1. Functions under test — numeric helpers whose domain ends exactly
**      where an option does: logit () and logitf () (poles at 0 and 1),
**      decibels () (needs a positive finite ratio), saturate () (total:
**      takes NaN and the infinities), and clamp01 (), whose comparisons
**      let a NaN through
**   2. Hegel tests          — properties that must hold for every draw
**      (the options keep the draw inside the function's domain), and
**      "can find" properties that must FAIL: they assert that the special
**      value never turns up, so a failing run is the value being found
**   3. Makefile runner      — TESTS_PASS; every property runs in fork mode
**      and in nofork mode; main exits 0 when each "holds" run passed, each
**      "finds" run failed, and the same-seed runs of the plain draws, zero
**      options and NULL options drew the same values */

#include "hegel_c.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Layer 1: functions under test ---- */

/* Log-odds of a probability: finite on the open interval (0, 1) only. */
static double logit (double p)
{
  return log (p / (1 - p));
}

static float logitf (float p)
{
  return logf (p / (1 - p));
}

/* A power ratio in dB: finite for a positive finite ratio only. */
static double decibels (double ratio)
{
  return 10 * log10 (ratio);
}

/* Any double as a finite one: NaN is 0, an infinity the largest finite
** value of its sign. */
static double saturate (double x)
{
  if (isnan (x)) return 0;
  if (isinf (x)) return x > 0 ? DBL_MAX : -DBL_MAX;
  return x;
}

/* x limited to [0, 1].  A NaN fails both comparisons and comes back out. */
static double clamp01 (double x)
{
  return x < 0 ? 0 : x > 1 ? 1 : x;
}

/* ---- Layer 2: properties that must hold ---- */

static const hegel_float_options open_both = { .exclude_min = true, .exclude_max = true };
static const hegel_float_options with_nan = { .allow_nan = true };
static const hegel_float_options finite_only = { .allow_infinity = HEGEL_OFF };
static const hegel_float_options no_options = { 0 };

static void holds_open_unit_interval (hegel_testcase * tc)
{
  double p = hegel_draw_double_with (tc, 0.0, 1.0, &open_both);
  HEGEL_ASSERT (p > 0 && p < 1, "p = %.17g is not inside (0, 1)", p);
  HEGEL_ASSERT (isfinite (logit (p)), "logit (%.17g) = %g", p, logit (p));
}

static void holds_open_unit_interval_f32 (hegel_testcase * tc)
{
  float p = hegel_draw_float_with (tc, 0.0f, 1.0f, &open_both);
  HEGEL_ASSERT (p > 0 && p < 1, "p = %.9g is not inside (0, 1)", (double) p);
  HEGEL_ASSERT (isfinite (logitf (p)), "logitf (%.9g) = %g", (double) p, (double) logitf (p));
}

/* Both ends excluded, one of them infinite: every positive finite double. */
static void holds_positive_finite (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, 0.0, INFINITY, &open_both);
  HEGEL_ASSERT (x > 0 && isfinite (x), "x = %g is not positive and finite", x);
  HEGEL_ASSERT (isfinite (decibels (x)), "decibels (%g) = %g", x, decibels (x));
}

static void holds_any_double (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, -INFINITY, INFINITY, &with_nan);
  double y = saturate (x);
  HEGEL_ASSERT (isfinite (y), "saturate (%g) = %g", x, y);
  if (isfinite (x)) HEGEL_ASSERT (y == x, "saturate changed the finite %g to %g", x, y);
}

static void holds_finite_only (hegel_testcase * tc)
{
  double d = hegel_draw_double_with (tc, -INFINITY, INFINITY, &finite_only);
  float f = hegel_draw_float_with (tc, -INFINITY, INFINITY, &finite_only);
  double h = hegel_draw_double_with (tc, 1e300, INFINITY, &finite_only);
  HEGEL_ASSERT (isfinite (d), "double draw gave %g with allow_infinity off", d);
  HEGEL_ASSERT (isfinite (f), "float draw gave %g with allow_infinity off", (double) f);
  HEGEL_ASSERT (isfinite (h) && h >= 1e300, "half-bounded draw gave %g", h);
}

/* NaN needs allow_nan: no other combination gives one. */
static void holds_never_nan_unasked (hegel_testcase * tc)
{
  double a = hegel_draw_double (tc, -INFINITY, INFINITY);
  double b = hegel_draw_double_with (tc, -INFINITY, INFINITY, &no_options);
  double c = hegel_draw_double_with (tc, -INFINITY, INFINITY, NULL);
  double d = hegel_draw_double_with (tc, -INFINITY, INFINITY,
                                     &(hegel_float_options){ .allow_infinity = HEGEL_ON });
  float f = hegel_draw_float_with (tc, -INFINITY, INFINITY, &open_both);
  HEGEL_ASSERT (!isnan (a) && !isnan (b) && !isnan (c) && !isnan (d) && !isnan (f),
                "NaN without allow_nan: %g %g %g %g %g", a, b, c, d, (double) f);
  double y = clamp01 (b);               /* so clamp01's hole stays out of reach */
  HEGEL_ASSERT (y >= 0 && y <= 1, "clamp01 (%g) = %g", b, y);
}

/* Drawn bounds, each end excluded or not: the value is inside, and never
** an excluded bound.  Doubles and floats. */
static void holds_drawn_bounds (hegel_testcase * tc)
{
  double lo = hegel_draw_double (tc, -1e6, 1e6);
  double hi = hegel_draw_double (tc, lo, 1e6);
  hegel_float_options o = { .exclude_min = hegel_draw_bool (tc),
                            .exclude_max = hegel_draw_bool (tc) };
  /* Room for a value once the excluded ends are gone. */
  hegel_assume (tc, nextafter (nextafter (lo, INFINITY), INFINITY) < hi);
  double v = hegel_draw_double_with (tc, lo, hi, &o);
  HEGEL_ASSERT (v >= lo && v <= hi, "%.17g is outside [%.17g, %.17g]", v, lo, hi);
  HEGEL_ASSERT (!(o.exclude_min && v == lo), "drew the excluded minimum %.17g", lo);
  HEGEL_ASSERT (!(o.exclude_max && v == hi), "drew the excluded maximum %.17g", hi);

  float flo = hegel_draw_float (tc, -1e6f, 1e6f);
  float fhi = hegel_draw_float (tc, flo, 1e6f);
  hegel_assume (tc, nextafterf (nextafterf (flo, INFINITY), INFINITY) < fhi);
  float fv = hegel_draw_float_with (tc, flo, fhi, &o);
  HEGEL_ASSERT (fv >= flo && fv <= fhi, "%.9g is outside [%.9g, %.9g]", (double) fv,
                (double) flo, (double) fhi);
  HEGEL_ASSERT (!(o.exclude_min && fv == flo), "drew the excluded minimum %.9g", (double) flo);
  HEGEL_ASSERT (!(o.exclude_max && fv == fhi), "drew the excluded maximum %.9g", (double) fhi);
}

/* An excluded zero is both zeros, whichever sign the bound was written with. */
static void holds_excluded_zero (hegel_testcase * tc)
{
  double above = hegel_draw_double_with (tc, -0.0, 1.0,
                                         &(hegel_float_options){ .exclude_min = true });
  double below = hegel_draw_double_with (tc, -1.0, 0.0,
                                         &(hegel_float_options){ .exclude_max = true });
  HEGEL_ASSERT (above > 0, "(-0.0, 1] gave %g (sign bit %d)", above, signbit (above) != 0);
  HEGEL_ASSERT (below < 0, "[-1, 0.0) gave %g (sign bit %d)", below, signbit (below) != 0);
}

/* An excluded infinite bound excludes that infinity, not the other one. */
static void holds_excluded_infinity (hegel_testcase * tc)
{
  double a = hegel_draw_double_with (tc, -INFINITY, INFINITY,
                                     &(hegel_float_options){ .exclude_min = true });
  double b = hegel_draw_double_with (tc, -INFINITY, INFINITY,
                                     &(hegel_float_options){ .exclude_max = true });
  HEGEL_ASSERT (a != -INFINITY, "drew the excluded -inf");
  HEGEL_ASSERT (b != INFINITY, "drew the excluded +inf");
}

/* ---- Layer 2: "can find" properties, which must fail ---- */

static void finds_nan (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, -INFINITY, INFINITY, &with_nan);
  HEGEL_ASSERT (!isnan (x), "found NaN");
}

static void finds_nan_f32 (hegel_testcase * tc)
{
  float x = hegel_draw_float_with (tc, -INFINITY, INFINITY, &with_nan);
  HEGEL_ASSERT (!isnan (x), "found NaN");
}

static void finds_positive_infinity (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, -INFINITY, INFINITY, &with_nan);
  HEGEL_ASSERT (x != INFINITY, "found +inf");
}

static void finds_negative_infinity (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, -INFINITY, INFINITY, &with_nan);
  HEGEL_ASSERT (x != -INFINITY, "found -inf");
}

/* HEGEL_ON on a half-bounded range is the default said out loud. */
static void finds_infinity_asked_for (hegel_testcase * tc)
{
  float x = hegel_draw_float_with (tc, 0.0f, INFINITY,
                                   &(hegel_float_options){ .allow_infinity = HEGEL_ON });
  HEGEL_ASSERT (x >= 0 && x != INFINITY, "found %g", (double) x);
}

/* The exclusion is exact: the double right after an excluded minimum and
** the one right before an excluded maximum are drawn. */
static void finds_first_past_excluded_min (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, 1.0, 2.0, &(hegel_float_options){ .exclude_min = true });
  HEGEL_ASSERT (x != nextafter (1.0, 2.0), "found the first double above 1");
}

static void finds_last_before_excluded_max (hegel_testcase * tc)
{
  float x = hegel_draw_float_with (tc, 1.0f, 2.0f, &(hegel_float_options){ .exclude_max = true });
  HEGEL_ASSERT (x != nextafterf (2.0f, 1.0f), "found the last float below 2");
}

/* Excluding one end leaves the other in. */
static void finds_included_max (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, 1.0, 2.0, &(hegel_float_options){ .exclude_min = true });
  HEGEL_ASSERT (x != 2.0, "found the included maximum");
}

/* What allow_nan is for: clamp01's hole, out of reach of the plain draws
** (holds_never_nan_unasked), is found. */
static void finds_clamp_hole (hegel_testcase * tc)
{
  double x = hegel_draw_double_with (tc, -INFINITY, INFINITY, &with_nan);
  double y = clamp01 (x);
  HEGEL_ASSERT (y >= 0 && y <= 1, "clamp01 (%g) = %g", x, y);
}

/* ---- Layer 2: zero options are the plain draws ---- */

static int      variant;                /* 0 plain, 1 zero options, 2 NULL */
static uint64_t drawn_hash;             /* nofork runs: FNV-1a of every value */

static void mix (const void * p, size_t n)
{
  const unsigned char * b = p;
  for (size_t i = 0; i < n; i++) drawn_hash = (drawn_hash ^ b[i]) * 1099511628211ull;
}

static double a_double (hegel_testcase * tc, double lo, double hi)
{
  double v = variant == 0 ? hegel_draw_double (tc, lo, hi)
                          : hegel_draw_double_with (tc, lo, hi, variant == 1 ? &no_options : NULL);
  mix (&v, sizeof v);
  return v;
}

static float a_float (hegel_testcase * tc, float lo, float hi)
{
  float v = variant == 0 ? hegel_draw_float (tc, lo, hi)
                         : hegel_draw_float_with (tc, lo, hi, variant == 1 ? &no_options : NULL);
  mix (&v, sizeof v);
  return v;
}

static void draws_of_every_shape (hegel_testcase * tc)
{
  a_double (tc, 0.0, 1.0);
  a_double (tc, -1e300, 1e300);
  a_double (tc, 0.0, INFINITY);
  a_double (tc, -INFINITY, -1.0);
  a_double (tc, -INFINITY, INFINITY);
  a_float (tc, -1.0f, 1.0f);
  a_float (tc, -INFINITY, 0.0f);
  a_float (tc, -INFINITY, INFINITY);
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

typedef struct {
  const char * name;
  void (*prop) (hegel_testcase *);
} property;

static const property holds[] = {
  { "(0, 1) keeps logit finite", holds_open_unit_interval },
  { "(0, 1) keeps logitf finite", holds_open_unit_interval_f32 },
  { "(0, inf) is positive and finite", holds_positive_finite },
  { "saturate takes every double", holds_any_double },
  { "allow_infinity off: finite", holds_finite_only },
  { "no NaN without allow_nan", holds_never_nan_unasked },
  { "drawn bounds, excluded or not", holds_drawn_bounds },
  { "an excluded zero is both zeros", holds_excluded_zero },
  { "an excluded infinity", holds_excluded_infinity },
};

static const property finds[] = {
  { "NaN (double)", finds_nan },
  { "NaN (float)", finds_nan_f32 },
  { "+inf", finds_positive_infinity },
  { "-inf", finds_negative_infinity },
  { "+inf with HEGEL_ON", finds_infinity_asked_for },
  { "the double after an excluded min", finds_first_past_excluded_min },
  { "the float before an excluded max", finds_last_before_excluded_max },
  { "the maximum that stays included", finds_included_max },
  { "clamp01's NaN hole", finds_clamp_hole },
};

int main (void)
{
  int n_holds = (int) (sizeof holds / sizeof holds[0]);
  int n_finds = (int) (sizeof finds / sizeof finds[0]);
  int broken = 0, missed = 0, differ = 0;

  hegel_run_options o = { .test_cases = 500 };
  for (int i = 0; i < n_holds; i++)
    for (int fork_mode = 0; fork_mode <= 1; fork_mode++) {
      int rc = fork_mode ? hegel_run_test_with (holds[i].prop, &o)
                         : hegel_run_test_nofork_with (holds[i].prop, &o);
      if (rc) printf ("BROKEN (%s): %s\n", fork_mode ? "fork" : "nofork", holds[i].name);
      broken += rc != 0;
    }

  /* Measured on libhegel 0.53.5: NaN and each infinity are about one draw
  ** in 60, the value next to an excluded bound one in 110 (the rarest
  ** here).  5000 cases miss that one less than once in 1e15 runs. */
  o.test_cases = 5000;
  for (int i = 0; i < n_finds; i++)
    for (int fork_mode = 0; fork_mode <= 1; fork_mode++) {
      int rc = fork_mode ? hegel_run_test_with (finds[i].prop, &o)
                         : hegel_run_test_nofork_with (finds[i].prop, &o);
      if (!rc) printf ("NOT FOUND (%s): %s\n", fork_mode ? "fork" : "nofork", finds[i].name);
      missed += rc == 0;
    }

  /* Same seed, three ways of asking for a draw with no option. */
  uint64_t hashes[3];
  hegel_run_options seeded = { .test_cases = 300, .has_seed = 1, .seed = 20261210 };
  for (variant = 0; variant < 3; variant++) {
    drawn_hash = 14695981039346656037ull;
    broken += hegel_run_test_nofork_with (draws_of_every_shape, &seeded) != 0;
    hashes[variant] = drawn_hash;
  }
  differ = hashes[1] != hashes[0] || hashes[2] != hashes[0];
  printf ("values drawn: plain %016llx, zero options %016llx, NULL %016llx%s\n",
          (unsigned long long) hashes[0], (unsigned long long) hashes[1],
          (unsigned long long) hashes[2], differ ? "  DIFFERENT" : "");

  printf ("%d of %d runs that must pass failed, %d of %d values never found\n", broken,
          2 * n_holds + 3, missed, 2 * n_finds);
  return broken != 0 || missed != 0 || differ;
}
