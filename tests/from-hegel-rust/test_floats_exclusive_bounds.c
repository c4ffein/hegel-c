/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/* RUST_SOURCE: tests/test_floats.rs::f64_tests::exclusive_min
** Also: f64_tests::exclusive_max, ::exclusive_min_and_max, ::fuzz_floats_bounds,
** and the same four in f32_tests (the Rust tests are one macro, float_tests!,
** instantiated for f32 and f64).
** Rust tests do:
**   exclusive_min:  min = finite float; assume(min.next_up().is_finite());
**                   n = draw(floats().min_value_exclusive(min)); assert n > min
**   exclusive_max:  max = finite float; assume(max.next_down().is_finite());
**                   n = draw(floats().max_value_exclusive(max)); assert n < max
**   exclusive_min_and_max: a, b finite; min = a.min(b); max = a.max(b);
**                   assume(min.next_up() < max);
**                   n = draw(floats().min_value_exclusive(min).max_value_exclusive(max));
**                   assert n > min && n < max
**   fuzz_floats_bounds: low, high = optional(finite float), swapped if low > high;
**                   exmin = low.is_some() && draw(booleans()), exmax likewise;
**                   with both bounds, assume the range is not emptied by the
**                   exclusions and is not [0.0, -0.0]; val = draw(floats() with
**                   those bounds); if val is finite: low <= val <= high, and val
**                   is not an excluded bound
**
** Mapping: floats().allow_nan(false).allow_infinity(false) is the plain draw
** over [-MAX, MAX] (the engine call hegel-rust makes).  An absent bound is
** -INFINITY / INFINITY.  hegel-rust's defaults: NaN allowed only with no bound
** at all (hegel-c: allow_nan, opt-in), infinities allowed unless both bounds
** are given (hegel-c's default too).
*/
#include <float.h>
#include <math.h>
#include <stdio.h>

#include "hegel_c.h"

static const hegel_float_options excl_min = { .exclude_min = true };
static const hegel_float_options excl_max = { .exclude_max = true };
static const hegel_float_options excl_both = { .exclude_min = true, .exclude_max = true };

/* ---- f64 ---- */

static void test_f64_exclusive_min (hegel_testcase * tc) {
  double min = hegel_draw_double (tc, -DBL_MAX, DBL_MAX);
  hegel_assume (tc, isfinite (nextafter (min, INFINITY)));
  double n = hegel_draw_double_with (tc, min, INFINITY, &excl_min);
  HEGEL_ASSERT (n > min, "%g should be > %g", n, min);
}

static void test_f64_exclusive_max (hegel_testcase * tc) {
  double max = hegel_draw_double (tc, -DBL_MAX, DBL_MAX);
  hegel_assume (tc, isfinite (nextafter (max, -INFINITY)));
  double n = hegel_draw_double_with (tc, -INFINITY, max, &excl_max);
  HEGEL_ASSERT (n < max, "%g should be < %g", n, max);
}

static void test_f64_exclusive_min_and_max (hegel_testcase * tc) {
  double a = hegel_draw_double (tc, -DBL_MAX, DBL_MAX);
  double b = hegel_draw_double (tc, -DBL_MAX, DBL_MAX);
  double min = fmin (a, b);
  double max = fmax (a, b);
  hegel_assume (tc, nextafter (min, INFINITY) < max);
  double n = hegel_draw_double_with (tc, min, max, &excl_both);
  HEGEL_ASSERT (n > min && n < max, "%g should be in (%g, %g)", n, min, max);
}

static void test_f64_fuzz_floats_bounds (hegel_testcase * tc) {
  /* optional(): a present/absent bit in an OPTIONAL span, then the value */
  hegel_start_span (tc, HEGEL_SPAN_OPTIONAL);
  bool has_low = hegel_draw_bool (tc);
  double low = has_low ? hegel_draw_double (tc, -DBL_MAX, DBL_MAX) : 0;
  hegel_stop_span (tc, 0);
  hegel_start_span (tc, HEGEL_SPAN_OPTIONAL);
  bool has_high = hegel_draw_bool (tc);
  double high = has_high ? hegel_draw_double (tc, -DBL_MAX, DBL_MAX) : 0;
  hegel_stop_span (tc, 0);

  if (has_low && has_high && low > high) {
    double t = low;
    low = high;
    high = t;
  }

  bool exmin = has_low && hegel_draw_bool (tc);
  bool exmax = has_high && hegel_draw_bool (tc);

  if (has_low && has_high) {
    double effective_lo = exmin ? nextafter (low, INFINITY) : low;
    double effective_hi = exmax ? nextafter (high, -INFINITY) : high;
    hegel_assume (tc, effective_lo <= effective_hi);
    if (effective_lo == 0 && effective_hi == 0)
      hegel_assume (tc, !(!signbit (effective_lo) && signbit (effective_hi)));
  }

  hegel_float_options o = { .allow_nan = !has_low && !has_high,
                            .exclude_min = exmin, .exclude_max = exmax };
  double val = hegel_draw_double_with (tc, has_low ? low : -INFINITY,
                                       has_high ? high : INFINITY, &o);

  if (isfinite (val)) {
    if (has_low) HEGEL_ASSERT (val >= low, "%g should be >= %g", val, low);
    if (has_high) HEGEL_ASSERT (val <= high, "%g should be <= %g", val, high);
    if (exmin) HEGEL_ASSERT (val != low, "%g should not equal excluded min %g", val, low);
    if (exmax) HEGEL_ASSERT (val != high, "%g should not equal excluded max %g", val, high);
  }
}

/* ---- f32 ---- */

static void test_f32_exclusive_min (hegel_testcase * tc) {
  float min = hegel_draw_float (tc, -FLT_MAX, FLT_MAX);
  hegel_assume (tc, isfinite (nextafterf (min, INFINITY)));
  float n = hegel_draw_float_with (tc, min, INFINITY, &excl_min);
  HEGEL_ASSERT (n > min, "%g should be > %g", (double) n, (double) min);
}

static void test_f32_exclusive_max (hegel_testcase * tc) {
  float max = hegel_draw_float (tc, -FLT_MAX, FLT_MAX);
  hegel_assume (tc, isfinite (nextafterf (max, -INFINITY)));
  float n = hegel_draw_float_with (tc, -INFINITY, max, &excl_max);
  HEGEL_ASSERT (n < max, "%g should be < %g", (double) n, (double) max);
}

static void test_f32_exclusive_min_and_max (hegel_testcase * tc) {
  float a = hegel_draw_float (tc, -FLT_MAX, FLT_MAX);
  float b = hegel_draw_float (tc, -FLT_MAX, FLT_MAX);
  float min = fminf (a, b);
  float max = fmaxf (a, b);
  hegel_assume (tc, nextafterf (min, INFINITY) < max);
  float n = hegel_draw_float_with (tc, min, max, &excl_both);
  HEGEL_ASSERT (n > min && n < max, "%g should be in (%g, %g)", (double) n, (double) min,
                (double) max);
}

static void test_f32_fuzz_floats_bounds (hegel_testcase * tc) {
  hegel_start_span (tc, HEGEL_SPAN_OPTIONAL);
  bool has_low = hegel_draw_bool (tc);
  float low = has_low ? hegel_draw_float (tc, -FLT_MAX, FLT_MAX) : 0;
  hegel_stop_span (tc, 0);
  hegel_start_span (tc, HEGEL_SPAN_OPTIONAL);
  bool has_high = hegel_draw_bool (tc);
  float high = has_high ? hegel_draw_float (tc, -FLT_MAX, FLT_MAX) : 0;
  hegel_stop_span (tc, 0);

  if (has_low && has_high && low > high) {
    float t = low;
    low = high;
    high = t;
  }

  bool exmin = has_low && hegel_draw_bool (tc);
  bool exmax = has_high && hegel_draw_bool (tc);

  if (has_low && has_high) {
    float effective_lo = exmin ? nextafterf (low, INFINITY) : low;
    float effective_hi = exmax ? nextafterf (high, -INFINITY) : high;
    hegel_assume (tc, effective_lo <= effective_hi);
    if (effective_lo == 0 && effective_hi == 0)
      hegel_assume (tc, !(!signbit (effective_lo) && signbit (effective_hi)));
  }

  hegel_float_options o = { .allow_nan = !has_low && !has_high,
                            .exclude_min = exmin, .exclude_max = exmax };
  float val = hegel_draw_float_with (tc, has_low ? low : -INFINITY,
                                     has_high ? high : INFINITY, &o);

  if (isfinite (val)) {
    if (has_low)
      HEGEL_ASSERT (val >= low, "%g should be >= %g", (double) val, (double) low);
    if (has_high)
      HEGEL_ASSERT (val <= high, "%g should be <= %g", (double) val, (double) high);
    if (exmin)
      HEGEL_ASSERT (val != low, "%g should not equal excluded min %g", (double) val,
                    (double) low);
    if (exmax)
      HEGEL_ASSERT (val != high, "%g should not equal excluded max %g", (double) val,
                    (double) high);
  }
}

/* Layer 3: runner */

int main (void) {
  static const struct {
    const char * name;
    void (*fn) (hegel_testcase *);
  } tests[] = {
    { "f64 exclusive_min", test_f64_exclusive_min },
    { "f64 exclusive_max", test_f64_exclusive_max },
    { "f64 exclusive_min_and_max", test_f64_exclusive_min_and_max },
    { "f64 fuzz_floats_bounds", test_f64_fuzz_floats_bounds },
    { "f32 exclusive_min", test_f32_exclusive_min },
    { "f32 exclusive_max", test_f32_exclusive_max },
    { "f32 exclusive_min_and_max", test_f32_exclusive_min_and_max },
    { "f32 fuzz_floats_bounds", test_f32_fuzz_floats_bounds },
  };
  int errors = 0;

  for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++)
    if (hegel_run_test_result (tests[i].fn) != 0) {
      fprintf (stderr, "ERROR: %s should pass\n", tests[i].name);
      errors++;
    }

  if (errors > 0) {
    fprintf (stderr, "%d check(s) failed\n", errors);
    return (1);
  }
  return (0);
}
